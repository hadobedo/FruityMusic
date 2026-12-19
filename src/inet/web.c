// web.c - see web.h
// GPL-3.0-or-later (see LICENSE).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "web.h"

int web_split(const char *url, int *tls, char *host, int *port, char *path) {
    if (!strncasecmp(url, "https://", 8)) { *tls = 1; url += 8; }
    else if (!strncasecmp(url, "http://", 7)) { *tls = 0; url += 7; }
    else return -1;
    size_t hl = strcspn(url, "/?#"); const char *rest = url + hl, *at = memchr(url, '@', hl);
    if (at) { hl -= (size_t)(at + 1 - url); url = at + 1; }   // (a user name before the host: not sent)
    if (!hl || hl >= 200) return -1;
    memcpy(host, url, hl); host[hl] = 0;
    *port = *tls ? 443 : 80;
    char *c = strchr(host, ':');
    if (c) { *c = 0; *port = atoi(c + 1); if (*port < 1 || *port > 65535) return -1; }
    for (const char *h = host; *h; h++) if ((unsigned char)*h <= ' ' || (unsigned char)*h > 126) return -1;
    size_t o = 0;
    if (*rest != '/') path[o++] = '/';
    for (; *rest && *rest != '#'; rest++) {
        unsigned char b = (unsigned char)*rest;
        if (o + 4 >= WEB_URL) return -1;
        if (b <= ' ' || b > 126 || b == '"' || b == '<' || b == '>') o += (size_t)sprintf(path + o, "%%%02X", b);
        else path[o++] = (char)b;
    }
    path[o] = 0;
    return host[0] ? 0 : -1;
}

void web_join(const char *base, const char *ref, char *out, size_t n) {
    char r[WEB_URL];
    const char *s = strstr(base, "://"), *host = s ? s + 3 : base, *root = host + strcspn(host, "/?#");
    if (!strncasecmp(ref, "http://", 7) || !strncasecmp(ref, "https://", 8)) snprintf(r, sizeof r, "%s", ref);
    else if (ref[0] == '/' && ref[1] == '/') snprintf(r, sizeof r, "%.*s%s", s ? (int)(s + 1 - base) : 0, base, ref);
    else if (ref[0] == '/') snprintf(r, sizeof r, "%.*s%s", (int)(root - base), base, ref);
    else {
        size_t end = strcspn(root, "?#"), dir = end;
        if (ref[0] != '?') while (dir && root[dir - 1] != '/') dir--;
        snprintf(r, sizeof r, "%.*s%s%s", (int)((size_t)(root - base) + dir), base, dir ? "" : "/", ref);
    }
    snprintf(out, n, "%s", r);
}

struct web { int timeout_ms, next; char why[200]; struct { http_client *h; char host[200]; int port, tls; } c[2]; };
web *web_new(int timeout_ms) { web *w = calloc(1, sizeof *w); if (w) w->timeout_ms = timeout_ms; return w; }
void web_free(web *w) { if (w) { http_free(w->c[0].h); http_free(w->c[1].h); free(w); } }
const char *web_why(web *w) { return w->why; }

int web_get(web *w, const char *url, const char *headers, http_resp *r, size_t max, char *last) {
    char cur[WEB_URL], host[200], path[WEB_URL], hdr[512]; int tls, port;
    snprintf(cur, sizeof cur, "%s", url); snprintf(hdr, sizeof hdr, WEB_AGENT "%s", headers ? headers : "");
    w->why[0] = 0;
    for (int hop = 0; hop <= 5; hop++) {
        if (web_split(cur, &tls, host, &port, path)) { snprintf(w->why, sizeof w->why, "not a web address"); return NET_EPROTO; }
        int k = 0;
        while (k < 2 && !(w->c[k].h && w->c[k].port == port && w->c[k].tls == tls && !strcmp(w->c[k].host, host))) k++;
        if (k == 2) {
            k = w->next; http_free(w->c[k].h);
            if (!(w->c[k].h = http_new(host, port, tls))) return NET_ENOMEM;
            http_timeout(w->c[k].h, w->timeout_ms);
            snprintf(w->c[k].host, sizeof w->c[k].host, "%s", host); w->c[k].port = port; w->c[k].tls = tls;
        }
        w->next = !k;
        int e = http_request(w->c[k].h, "GET", path, hdr, NULL, 0, r, max);
        if (e != NET_OK) { snprintf(w->why, sizeof w->why, "%s", http_why(w->c[k].h)); return e; }
        char to[WEB_URL];
        if (r->status >= 300 && r->status < 400 && http_header(r, "Location", to, sizeof to)) {
            http_resp_free(r); web_join(cur, to, cur, sizeof cur); continue;
        }
        if (last) snprintf(last, WEB_URL, "%s", cur);
        return NET_OK;
    }
    snprintf(w->why, sizeof w->why, "too many redirects");
    return NET_EPROTO;
}
