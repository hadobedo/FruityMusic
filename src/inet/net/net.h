// net.h - internet radio's own connections: TCP with TLS 1.2 on top (BearSSL, certificates checked against the built-in
// roots) and HTTP/1.1 requests. Plain C on BSD sockets: the same code runs on the PS5 and on a PC (tests/inet).
// From FruitChat (net/, GPL-3.0). One thread per connection: nothing here locks.
#pragma once
// src/net/net.h (libSceHttp, for the servers) has functions of the same names
#define net_open inet_net_open
#define net_read inet_net_read
#define net_write inet_net_write
#define net_close inet_net_close
#define net_why inet_net_why
#include <stddef.h>
#include <stdint.h>

enum {
    NET_OK = 0,
    NET_TIMEOUT = -1,     // nothing arrived in time (the connection is still good)
    NET_CLOSED = -2,      // the other side closed it
    NET_EDNS = -3,        // the name didn't resolve
    NET_ECONN = -4,    // no TCP connection
    NET_ETLS = -5,        // the TLS handshake or a record failed (net_why says which BearSSL error)
    NET_ECERT = -6,       // the server's certificate was refused
    NET_ECLOCK = -7,      // the certificate isn't valid at the console's date: the clock is wrong
    NET_EIO = -8,         // a socket error
    NET_EPROTO = -9,      // the server sent something that isn't HTTP
    NET_ETOOBIG = -10,    // more than the caller's limit
    NET_ENOMEM = -11,
};
const char *net_strerror(int e);

// ---- entropy and time (rng.c)
int net_random(void *buf, size_t n);            // 0, or -1 when the system has none
void net_test_time(int64_t unix_seconds);       // tests: the date certificates are checked at (0: the real clock)

// ---- connections (conn.c)
typedef struct nconn nconn;
// tls: 1 = TLS 1.2 with the server's certificate checked against the built-in roots (trust_anchors.h) and its name.
// why: a line for the log on failure (may be NULL). *err: NET_E* on failure (may be NULL).
nconn *net_open(const char *host, int port, int tls, int timeout_ms, int *err, char *why, size_t why_n);
int net_read(nconn *c, void *buf, size_t n, int timeout_ms);   // > 0 bytes, NET_TIMEOUT, NET_CLOSED or NET_E*
int net_write(nconn *c, const void *buf, size_t n);            // all of it (flushed), or NET_E*
void net_close(nconn *c);
const char *net_why(nconn *c);                  // the last failure on this connection, for the log
const char *net_dns_via(void);                  // how the last name was resolved ("sceNetResolver", "getaddrinfo"), for the log

// ---- HTTP/1.1 (http.c): requests to one host over one kept-alive connection
typedef struct http_client http_client;
typedef struct {
    int status;            // 200, 404, ...
    char *headers;         // the raw header block ("Name: value\r\n...", 0-terminated)
    char *body;            // 0-terminated (also for binary: len says how much)
    size_t len;
} http_resp;
http_client *http_new(const char *host, int port, int tls);
void http_free(http_client *h);
// headers: extra request lines, each ending "\r\n" (or NULL). body may be NULL. max_body: the largest answer accepted.
// 0: *out is filled (http_resp_free it). NET_E*: nothing to free; http_why(h) has a line for the log.
int http_request(http_client *h, const char *method, const char *path, const char *headers,
                 const void *body, size_t body_len, http_resp *out, size_t max_body);
void http_resp_free(http_resp *r);
int http_header(const http_resp *r, const char *name, char *out, size_t n);   // 1: found (out: its value), 0: not
const char *http_why(http_client *h);
void http_timeout(http_client *h, int ms);      // per read (default 15 s)

// ---- small helpers (http.c)
size_t net_base64(const uint8_t *in, size_t n, char *out);   // out: 4 * ((n + 2) / 3) + 1 bytes
