// conn.c - one connection: TCP, with TLS 1.2 (BearSSL) on top when asked. The TLS engine is driven by hand (not
// br_sslio) so a read can time out and leave the connection usable: a station's thread looks whether it is to stop.
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>
#include "bearssl.h"
#include "net.h"
#include "trust_anchors.h"   // TAs, TAs_NUM

int64_t net_time_(void);

struct nconn {
    int fd, tls, timeout_ms;
    br_ssl_client_context sc;
    br_x509_minimal_context xc;
    unsigned char *iobuf;
    char why[160];
};

const char *net_strerror(int e) {
    switch (e) {
    case NET_OK: return "ok"; case NET_TIMEOUT: return "timed out"; case NET_CLOSED: return "connection closed";
    case NET_EDNS: return "name not found"; case NET_ECONN: return "couldn't connect"; case NET_ETLS: return "TLS failed";
    case NET_ECERT: return "certificate refused"; case NET_ECLOCK: return "certificate date (check the console's clock)";
    case NET_EIO: return "network error"; case NET_EPROTO: return "bad answer"; case NET_ETOOBIG: return "answer too big";
    case NET_ENOMEM: return "out of memory"; default: return "error";
    }
}
const char *net_why(nconn *c) { return c && c->why[0] ? c->why : ""; }

// ---- names
#ifdef __PROSPERO__
int sceNetInit(void);
int sceNetPoolCreate(const char *, int, int);
int sceNetPoolDestroy(int);
int sceNetResolverCreate(const char *, int, int);
int sceNetResolverStartNtoa(int, const char *, struct in_addr *, int, int, int);
int sceNetResolverDestroy(int);
static int ps5_resolve(const char *host, struct in_addr *out) {
    static int inited; if (!inited) { sceNetInit(); inited = 1; }
    int pool = sceNetPoolCreate("inetdns", 16 * 1024, 0); if (pool < 0) return -1;
    int rid = sceNetResolverCreate("inetdns", pool, 0), r = -1;
    if (rid >= 0) { r = sceNetResolverStartNtoa(rid, host, out, 0, 0, 0) < 0 ? -1 : 0; sceNetResolverDestroy(rid); }
    sceNetPoolDestroy(pool);
    return r;
}
#endif
static const char *g_dns_via = "";
const char *net_dns_via(void) { return g_dns_via; }
static int resolve(const char *host, int port, struct sockaddr_in *a) {
    memset(a, 0, sizeof *a); a->sin_family = AF_INET; a->sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &a->sin_addr) == 1) return 0;
#ifdef __PROSPERO__
    if (ps5_resolve(host, &a->sin_addr) == 0) { g_dns_via = "sceNetResolver"; return 0; }
#endif
    struct addrinfo hints, *res = NULL; memset(&hints, 0, sizeof hints); hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, NULL, &hints, &res) == 0 && res) {
        a->sin_addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr; freeaddrinfo(res); g_dns_via = "getaddrinfo"; return 0;
    }
    return -1;
}

// ---- sockets
static int wait_fd(int fd, short ev, int timeout_ms) {   // 1 ready, 0 timeout, -1 error
    struct pollfd p = {fd, ev, 0};
    for (;;) { int r = poll(&p, 1, timeout_ms); if (r < 0 && errno == EINTR) continue; return r < 0 ? -1 : r > 0; }
}
static int tcp_connect(const struct sockaddr_in *a, int timeout_ms) {
    int fd = socket(AF_INET, SOCK_STREAM, 0); if (fd < 0) return -1;
    int fl = fcntl(fd, F_GETFL, 0); fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    int r = connect(fd, (const struct sockaddr *)a, sizeof *a);
    if (r < 0 && errno == EINPROGRESS) {
        int e = 0; socklen_t el = sizeof e;
        r = wait_fd(fd, POLLOUT, timeout_ms) == 1 && getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &el) == 0 && e == 0 ? 0 : -1;
    }
    if (r < 0) { close(fd); return -1; }
    fcntl(fd, F_SETFL, fl);
    int one = 1; setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
#ifdef SO_NOSIGPIPE
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    struct timeval tv = {timeout_ms / 1000, (timeout_ms % 1000) * 1000}; setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    return fd;
}
static ssize_t sock_send(int fd, const void *b, size_t n) {
#ifdef MSG_NOSIGNAL
    return send(fd, b, n, MSG_NOSIGNAL);
#else
    return send(fd, b, n, 0);
#endif
}

// ---- TLS
static int tls_fail(nconn *c) {
    int e = br_ssl_engine_last_error(&c->sc.eng);
    if (e == BR_ERR_OK) return NET_CLOSED;
    snprintf(c->why, sizeof c->why, "TLS error %d", e);
    if (e == BR_ERR_X509_EXPIRED) return NET_ECLOCK;
    if (e >= BR_ERR_X509_OK && e < BR_ERR_X509_OK + 32) return NET_ECERT;
    return NET_ETLS;
}
// Run the engine until one of `want` (BR_SSL_SENDAPP / BR_SSL_RECVAPP) is possible. 1, NET_TIMEOUT or a failure.
static int tls_pump(nconn *c, unsigned want, int timeout_ms) {
    br_ssl_engine_context *e = &c->sc.eng;
    for (;;) {
        unsigned st = br_ssl_engine_current_state(e);
        if (st == BR_SSL_CLOSED) return tls_fail(c);
        if (st & BR_SSL_SENDREC) {
            size_t n; unsigned char *b = br_ssl_engine_sendrec_buf(e, &n);
            ssize_t k = sock_send(c->fd, b, n);
            if (k <= 0) { if (k < 0 && errno == EINTR) continue; snprintf(c->why, sizeof c->why, "send: errno %d", errno); return NET_EIO; }
            br_ssl_engine_sendrec_ack(e, (size_t)k); continue;
        }
        if (st & want) return 1;
        if (st & BR_SSL_RECVREC) {
            int w = wait_fd(c->fd, POLLIN, timeout_ms);
            if (w == 0) return NET_TIMEOUT;
            if (w < 0) { snprintf(c->why, sizeof c->why, "poll: errno %d", errno); return NET_EIO; }
            size_t n; unsigned char *b = br_ssl_engine_recvrec_buf(e, &n);
            ssize_t k = recv(c->fd, b, n, 0);
            if (k == 0) return NET_CLOSED;
            if (k < 0) { if (errno == EINTR) continue; snprintf(c->why, sizeof c->why, "recv: errno %d", errno); return NET_EIO; }
            br_ssl_engine_recvrec_ack(e, (size_t)k); continue;
        }
        snprintf(c->why, sizeof c->why, "TLS engine stuck (state %x)", st); return NET_ETLS;
    }
}
static int tls_start(nconn *c, const char *host) {
    c->iobuf = malloc(BR_SSL_BUFSIZE_BIDI); if (!c->iobuf) return NET_ENOMEM;
    br_ssl_client_init_full(&c->sc, &c->xc, TAs, TAs_NUM);
    int64_t t = net_time_();
    br_x509_minimal_set_time(&c->xc, (uint32_t)(t / 86400 + 719528), (uint32_t)(t % 86400));
    br_ssl_engine_set_buffer(&c->sc.eng, c->iobuf, BR_SSL_BUFSIZE_BIDI, 1);
    unsigned char seed[32];
    if (net_random(seed, sizeof seed) == 0) br_ssl_engine_inject_entropy(&c->sc.eng, seed, sizeof seed);
    if (!br_ssl_client_reset(&c->sc, host, 0)) { snprintf(c->why, sizeof c->why, "no entropy for TLS"); return NET_ETLS; }
    int r = tls_pump(c, BR_SSL_SENDAPP, c->timeout_ms);
    return r == 1 ? NET_OK : r;
}

nconn *net_open(const char *host, int port, int tls, int timeout_ms, int *err, char *why, size_t why_n) {
    int e = NET_OK; nconn *c = calloc(1, sizeof *c);
    if (why && why_n) why[0] = 0;
    if (!c) { if (err) *err = NET_ENOMEM; return NULL; }
    c->fd = -1; c->tls = tls; c->timeout_ms = timeout_ms;
    struct sockaddr_in a;
    if (resolve(host, port, &a) != 0) { e = NET_EDNS; snprintf(c->why, sizeof c->why, "no address for %s", host); }
    else if ((c->fd = tcp_connect(&a, timeout_ms)) < 0) { e = NET_ECONN; snprintf(c->why, sizeof c->why, "connect %s:%d: errno %d", host, port, errno); }
    else if (tls) e = tls_start(c, host);
    if (e != NET_OK) {
        if (err) *err = e;
        if (why && why_n) snprintf(why, why_n, "%s%s%s", net_strerror(e), c->why[0] ? ": " : "", c->why);
        net_close(c); return NULL;
    }
    if (err) *err = NET_OK;
    return c;
}

int net_read(nconn *c, void *buf, size_t n, int timeout_ms) {
    if (!n) return 0;
    if (c->tls) {
        int r = tls_pump(c, BR_SSL_RECVAPP, timeout_ms); if (r != 1) return r;
        size_t have; unsigned char *b = br_ssl_engine_recvapp_buf(&c->sc.eng, &have);
        if (have > n) have = n;
        memcpy(buf, b, have); br_ssl_engine_recvapp_ack(&c->sc.eng, have);
        return (int)have;
    }
    int w = wait_fd(c->fd, POLLIN, timeout_ms);
    if (w == 0) return NET_TIMEOUT;
    if (w < 0) { snprintf(c->why, sizeof c->why, "poll: errno %d", errno); return NET_EIO; }
    for (;;) {
        ssize_t k = recv(c->fd, buf, n > 65536 ? 65536 : n, 0);
        if (k > 0) return (int)k;
        if (k == 0) return NET_CLOSED;
        if (errno != EINTR) { snprintf(c->why, sizeof c->why, "recv: errno %d", errno); return NET_EIO; }
    }
}

int net_write(nconn *c, const void *buf, size_t n) {
    const unsigned char *p = buf;
    if (c->tls) {
        while (n) {
            int r = tls_pump(c, BR_SSL_SENDAPP, c->timeout_ms); if (r != 1) return r == NET_TIMEOUT ? NET_EIO : r;
            size_t room; unsigned char *b = br_ssl_engine_sendapp_buf(&c->sc.eng, &room);
            if (room > n) room = n;
            memcpy(b, p, room); br_ssl_engine_sendapp_ack(&c->sc.eng, room);
            p += room; n -= room;
        }
        br_ssl_engine_flush(&c->sc.eng, 0);
        int r = tls_pump(c, BR_SSL_SENDAPP, c->timeout_ms);
        return r == 1 ? NET_OK : r == NET_TIMEOUT ? NET_EIO : r;
    }
    while (n) {
        ssize_t k = sock_send(c->fd, p, n);
        if (k <= 0) { if (k < 0 && errno == EINTR) continue; snprintf(c->why, sizeof c->why, "send: errno %d", errno); return NET_EIO; }
        p += k; n -= (size_t)k;
    }
    return NET_OK;
}

void net_close(nconn *c) {
    if (!c) return;
    if (c->fd >= 0) {
        if (c->tls && c->iobuf && br_ssl_engine_current_state(&c->sc.eng) != BR_SSL_CLOSED) {
            br_ssl_engine_close(&c->sc.eng);   // close_notify, best effort
            unsigned st = br_ssl_engine_current_state(&c->sc.eng);
            if (st & BR_SSL_SENDREC) { size_t n; unsigned char *b = br_ssl_engine_sendrec_buf(&c->sc.eng, &n); sock_send(c->fd, b, n); }
        }
        close(c->fd);
    }
    free(c->iobuf); free(c);
}
