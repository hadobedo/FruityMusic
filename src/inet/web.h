// web.h - addresses and whole answers for internet radio: the directory, playlists, HLS pieces, station logos.
// GPL-3.0-or-later (see LICENSE).
#pragma once
#include "net/net.h"

#define WEB_URL 2048
#define WEB_AGENT "User-Agent: FruitRadio/1.0\r\n"

// http:// or https:// only. 0, or -1. host: 200 bytes, path: WEB_URL bytes (what may not stand in a request %-coded)
int  web_split(const char *url, int *tls, char *host, int *port, char *path);
void web_join(const char *base, const char *ref, char *out, size_t n);   // ref as seen from base. out may be base

typedef struct web web;         // keeps the last two servers' connections open. One thread at a time
web *web_new(int timeout_ms);
void web_free(web *w);
// GET, following up to 5 redirects. NET_OK: r is the answer, whatever its status (http_resp_free it). NET_E*: nothing to
// free, web_why says more. last: where the answer came from (WEB_URL bytes), or NULL
int  web_get(web *w, const char *url, const char *headers, http_resp *r, size_t max, char *last);
const char *web_why(web *w);
