// http.c - HTTP/1.1 requests to one host over a kept-alive connection (Content-Length and chunked answers).
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "net.h"

#define HDR_MAX (32 * 1024)

struct http_client {
    char host[200]; int port, tls, timeout_ms;
    nconn *c;
    char why[200];
};

size_t net_base64(const uint8_t *in, size_t n, char *out) {
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[o++] = T[v >> 18]; out[o++] = T[v >> 12 & 63];
        out[o++] = i + 1 < n ? T[v >> 6 & 63] : '='; out[o++] = i + 2 < n ? T[v & 63] : '=';
    }
    out[o] = 0; return o;
}

http_client *http_new(const char *host, int port, int tls) {
    http_client *h = calloc(1, sizeof *h); if (!h) return NULL;
    snprintf(h->host, sizeof h->host, "%s", host); h->port = port; h->tls = tls; h->timeout_ms = 15000;
    return h;
}
void http_free(http_client *h) { if (h) { net_close(h->c); free(h); } }
const char *http_why(http_client *h) { return h->why; }
void http_timeout(http_client *h, int ms) { h->timeout_ms = ms; }
void http_resp_free(http_resp *r) { if (r) { free(r->headers); free(r->body); r->headers = r->body = NULL; r->len = 0; } }

int http_header(const http_resp *r, const char *name, char *out, size_t n) {
    size_t nl = strlen(name);
    for (const char *p = r->headers; p && *p; ) {
        const char *e = strstr(p, "\r\n"); if (!e) e = p + strlen(p);
        if ((size_t)(e - p) > nl && p[nl] == ':' && strncasecmp(p, name, nl) == 0) {
            const char *v = p + nl + 1; while (v < e && (*v == ' ' || *v == '\t')) v++;
            size_t k = (size_t)(e - v); if (k >= n) k = n - 1;
            memcpy(out, v, k); out[k] = 0; return 1;
        }
        p = *e ? e + 2 : e;
    }
    if (n) out[0] = 0;
    return 0;
}

// A reader with a look-ahead buffer over the connection
typedef struct { http_client *h; char buf[8192]; size_t at, n; } rd;
static int rd_fill(rd *r) {
    int k = net_read(r->h->c, r->buf, sizeof r->buf, r->h->timeout_ms);
    if (k <= 0) return k == 0 ? NET_EIO : k;
    r->at = 0; r->n = (size_t)k; return NET_OK;
}
static int rd_byte(rd *r) { if (r->at == r->n) { int e = rd_fill(r); if (e) return e; } return (unsigned char)r->buf[r->at++]; }
static int rd_bytes(rd *r, char *out, size_t n) {
    while (n) {
        if (r->at == r->n) { int e = rd_fill(r); if (e) return e; }
        size_t k = r->n - r->at; if (k > n) k = n;
        memcpy(out, r->buf + r->at, k); r->at += k; out += k; n -= k;
    }
    return NET_OK;
}
static int rd_line(rd *r, char *out, size_t n) {   // without its CRLF
    size_t o = 0;
    for (;;) {
        int c = rd_byte(r); if (c < 0) return c;
        if (c == '\n') { if (o && out[o - 1] == '\r') o--; out[o] = 0; return NET_OK; }
        if (o + 1 >= n) return NET_EPROTO;
        out[o++] = (char)c;
    }
}

static int one_request(http_client *h, const char *method, const char *path, const char *headers,
                       const void *body, size_t body_len, http_resp *out, size_t max_body, int *sent_any, int *got_any) {
    char *req = malloc(strlen(path) + (headers ? strlen(headers) : 0) + 512); if (!req) return NET_ENOMEM;
    char port[16] = ""; if (h->port != (h->tls ? 443 : 80)) snprintf(port, sizeof port, ":%d", h->port);
    int n = sprintf(req, "%s %s HTTP/1.1\r\nHost: %s%s\r\nAccept: */*\r\n%s", method, path, h->host, port, headers ? headers : "");
    if (body || !strcmp(method, "POST") || !strcmp(method, "PUT") || !strcmp(method, "PATCH")) n += sprintf(req + n, "Content-Length: %zu\r\n", body_len);
    n += sprintf(req + n, "\r\n");
    int e = net_write(h->c, req, (size_t)n); free(req);
    if (e == NET_OK && body_len) e = net_write(h->c, body, body_len);
    if (e != NET_OK) return e;
    *sent_any = 1;

    rd *r = malloc(sizeof *r); if (!r) return NET_ENOMEM;
    r->h = h; r->at = r->n = 0;
    char *hdr = malloc(HDR_MAX), line[4096]; size_t hn = 0; char *b = NULL; size_t len = 0, cap = 0;
    long clen = -1; int chunked = 0, closing = 0, status = 0;
    if (!hdr) { free(r); return NET_ENOMEM; }
    for (;;) {   // status line (skipping 1xx answers), then the headers
        if ((e = rd_line(r, line, sizeof line))) goto fail;
        *got_any = 1;
        if (sscanf(line, "HTTP/%*d.%*d %d", &status) != 1) { e = NET_EPROTO; goto fail; }
        hn = 0; clen = -1; chunked = 0;
        for (;;) {
            if ((e = rd_line(r, line, sizeof line))) goto fail;
            if (!line[0]) break;
            size_t l = strlen(line); if (hn + l + 3 > HDR_MAX) { e = NET_ETOOBIG; goto fail; }
            memcpy(hdr + hn, line, l); hn += l; hdr[hn++] = '\r'; hdr[hn++] = '\n';
            if (!strncasecmp(line, "Content-Length:", 15)) clen = atol(line + 15);
            else if (!strncasecmp(line, "Transfer-Encoding:", 18) && strcasestr(line + 18, "chunked")) chunked = 1;
            else if (!strncasecmp(line, "Connection:", 11) && strcasestr(line + 11, "close")) closing = 1;
        }
        if (status >= 200 || status == 101) break;
    }
    hdr[hn] = 0;
#define GROW(need) do { if (len + (need) + 1 > cap) { size_t nc = cap ? cap : 4096; while (nc < len + (need) + 1) nc *= 2; \
        if (len + (need) > max_body) { e = NET_ETOOBIG; goto fail; } char *nb = realloc(b, nc); if (!nb) { e = NET_ENOMEM; goto fail; } b = nb; cap = nc; } } while (0)
    if (!strcmp(method, "HEAD") || status == 204 || status == 304 || status == 101) { GROW(0); }
    else if (chunked) {
        for (;;) {
            if ((e = rd_line(r, line, sizeof line))) goto fail;
            size_t k = strtoul(line, NULL, 16);
            if (!k) { do { if ((e = rd_line(r, line, sizeof line))) goto fail; } while (line[0]); break; }   // trailers
            GROW(k); if ((e = rd_bytes(r, b + len, k))) goto fail; len += k;
            if ((e = rd_line(r, line, sizeof line))) goto fail;
        }
        GROW(0);
    } else if (clen >= 0) { GROW((size_t)clen); if (clen && (e = rd_bytes(r, b + len, (size_t)clen))) goto fail; len += (size_t)clen; }
    else {   // until the server closes
        closing = 1;
        for (;;) {
            GROW(4096); int k = r->at < r->n ? (int)(r->n - r->at) : net_read(h->c, b + len, 4096, h->timeout_ms);
            if (r->at < r->n) { if (k > 4096) k = 4096; memcpy(b + len, r->buf + r->at, (size_t)k); r->at += (size_t)k; }
            if (k == NET_CLOSED) break;
            if (k < 0) { e = k; goto fail; }
            len += (size_t)k;
        }
    }
#undef GROW
    b[len] = 0;
    out->status = status; out->headers = hdr; out->body = b; out->len = len;
    free(r);
    if (closing) { net_close(h->c); h->c = NULL; }
    return NET_OK;
fail:
    free(hdr); free(b); free(r);
    return e;
}

int http_request(http_client *h, const char *method, const char *path, const char *headers,
                 const void *body, size_t body_len, http_resp *out, size_t max_body) {
    memset(out, 0, sizeof *out); h->why[0] = 0;
    for (int attempt = 0; attempt < 2; attempt++) {
        int reused = h->c != NULL, e = NET_OK;
        if (!h->c) {
            h->c = net_open(h->host, h->port, h->tls, h->timeout_ms, &e, h->why, sizeof h->why);
            if (!h->c) return e;
        }
        int sent = 0, got = 0;
        e = one_request(h, method, path, headers, body, body_len, out, max_body, &sent, &got);
        if (e == NET_OK) return NET_OK;
        snprintf(h->why, sizeof h->why, "%s %s: %s%s%s", method, path, net_strerror(e), net_why(h->c)[0] ? ": " : "", net_why(h->c));
        net_close(h->c); h->c = NULL;
        // a kept-alive connection the server had already dropped: nothing came back, so ask again on a new one
        if (!(reused && !got && (e == NET_CLOSED || e == NET_EIO))) return e;
    }
    return NET_EIO;
}
