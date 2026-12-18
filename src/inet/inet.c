// inet.c - see inet.h
// GPL-3.0-or-later (see LICENSE).
#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include "inet.h"
#include "web.h"
#include "../jellyfin/json.h"

#define MAXS 120                    // stations a lookup lists
#define MAXC 250                    // countries
#define MAXF 100                    // favourites
typedef struct { char line1[96], line2[48], arg[64]; } choice;   // arg: what to look up ("tag pop", "cc US")
typedef struct { int state; char head[96]; int n; } list_head;   // state: 0 loading, 1 ready, 2 error
enum { L_LOADING, L_READY, L_ERROR };

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static void (*g_log)(const char *, ...);
static char g_file[256];
static pthread_t g_th; static int g_run, g_quit;
static list_head g_h[2];
static choice g_ch[MAXC];
static inet_st *g_st;               // MAXS (list 1)
static int g_favs_shown;            // list 1 is the favourites (it follows changes to them)
static inet_st *g_fav; static int g_nfav;   // MAXF
static inet_st g_last; static int g_have_last;
static char g_playing[40];
static char g_req[128]; static int g_req_seq, g_done_seq; static char g_click[40];   // a lookup waiting; a pick to report
static const char *GENRES[][2] = {
    {"Pop", "pop"}, {"Rock", "rock"}, {"Hip hop", "hip hop"}, {"R&B", "rnb"}, {"Country", "country"}, {"Dance", "dance"},
    {"Electronic", "electronic"}, {"House", "house"}, {"Jazz", "jazz"}, {"Classical", "classical"}, {"Blues", "blues"},
    {"Soul", "soul"}, {"Reggae", "reggae"}, {"Latin", "latin"}, {"Metal", "metal"}, {"Indie", "indie"}, {"Folk", "folk"},
    {"Oldies", "oldies"}, {"80s", "80s"}, {"90s", "90s"}, {"Chillout", "chillout"}, {"Lounge", "lounge"}, {"Ambient", "ambient"},
    {"Christmas", "christmas"}, {"News", "news"}, {"Talk", "talk"}, {"Sports", "sports"},
};
#define NGENRES (int)(sizeof GENRES / sizeof GENRES[0])

// ---- favourites and the last station: "fav\t..." / "last\t..." lines (uuid, name, url, cc, codec, kbps, hls, logo)
static void put_st(FILE *f, const char *what, const inet_st *s) {
    fprintf(f, "%s\t%s\t%s\t%s\t%s\t%s\t%d\t%d\t%s\n", what, s->uuid, s->name, s->url, s->cc, s->codec, s->kbps, s->hls, s->favicon);
}
static void save(void) {            // (g_mu held)
    char tmp[280]; snprintf(tmp, sizeof tmp, "%s.new", g_file);
    FILE *f = fopen(tmp, "w"); if (!f) return;
    fputs("# Internet radio: favourites and the last station played (tab-separated)\n", f);
    for (int i = 0; i < g_nfav; i++) put_st(f, "fav", &g_fav[i]);
    if (g_have_last) put_st(f, "last", &g_last);
    if (fclose(f) || rename(tmp, g_file)) remove(tmp);
}
static int field(char **p, char *o, size_t n) {
    if (!*p) return -1;
    char *e = strchr(*p, '\t'); size_t k = e ? (size_t)(e - *p) : strlen(*p);
    if (k >= n) k = n - 1;
    memcpy(o, *p, k); o[k] = 0; *p = e ? e + 1 : NULL; return 0;
}
static void load(void) {
    FILE *f = fopen(g_file, "r"); if (!f) return;
    char *l = malloc(4096); if (!l) { fclose(f); return; }
    while (fgets(l, 4096, f)) {
        l[strcspn(l, "\r\n")] = 0;
        char *p = l, what[8], k[16], h[8]; inet_st s; memset(&s, 0, sizeof s);
        if (field(&p, what, sizeof what) || field(&p, s.uuid, sizeof s.uuid) || field(&p, s.name, sizeof s.name) || field(&p, s.url, sizeof s.url) ||
            field(&p, s.cc, sizeof s.cc) || field(&p, s.codec, sizeof s.codec) || field(&p, k, sizeof k) || field(&p, h, sizeof h)) continue;
        field(&p, s.favicon, sizeof s.favicon);
        s.kbps = atoi(k); s.hls = atoi(h);
        if (!s.url[0]) continue;
        if (!strcmp(what, "fav") && g_nfav < MAXF) g_fav[g_nfav++] = s;
        else if (!strcmp(what, "last")) { g_last = s; g_have_last = 1; }
    }
    free(l); fclose(f);
}

// ---- the directory
static const char *arr(const char *b) { const char *p = b ? strchr(b, '[') : NULL; return p ? p : "[]"; }   // (not a list: an empty one)
static const char *g_srv[8] = { "de1.api.radio-browser.info", "de2.api.radio-browser.info", "fi1.api.radio-browser.info" };
static char g_srv_more[5][64]; static int g_nsrv = 3, g_good, g_srv_asked;
static int ask(web *w, const char *path, http_resp *r, size_t max, char *why, size_t wn) {   // 0: r (200)
    int e = NET_EIO;
    for (int k = 0; k < g_nsrv; k++) {
        int s = (g_good + k) % g_nsrv; char u[WEB_URL];
        snprintf(u, sizeof u, "https://%s%s", g_srv[s], path);
        e = web_get(w, u, NULL, r, max, NULL);
        if (e == NET_OK && r->status == 200) { g_good = s; return 0; }
        if (e == NET_OK) { snprintf(why, wn, "HTTP %d", r->status); http_resp_free(r); }
        else snprintf(why, wn, "%s", net_strerror(e));
        if (g_log) g_log("inet: directory %s: %s (%s)", g_srv[s], why, web_why(w));
    }
    return -1;
}
static void more_servers(web *w) {   // the directory's own list of its servers, once (the three above answered on 2026-12-17)
    http_resp r; char why[64]; g_srv_asked = 1;
    if (ask(w, "/json/servers", &r, 64 * 1024, why, sizeof why)) return;
    const char *it = arr(r.body), *o;
    while ((o = json_next(&it)) && g_nsrv < 8) {
        char name[64]; json_get(o, "name", name, sizeof name);
        int have = !name[0] || strchr(name, '/') || strlen(name) > 60;
        for (int k = 0; k < g_nsrv && !have; k++) have = !strcasecmp(g_srv[k], name);
        if (!have) { snprintf(g_srv_more[g_nsrv - 3], sizeof g_srv_more[0], "%s", name); g_srv[g_nsrv] = g_srv_more[g_nsrv - 3]; g_nsrv++; }
    }
    http_resp_free(&r);
}
static void whole_letters(char *s) {   // a name cut short: no half letter at its end
    size_t n = strlen(s), k = n;
    while (k && ((unsigned char)s[k - 1] & 0xC0) == 0x80) k--;
    if (k && ((unsigned char)s[k - 1] & 0x80)) {
        unsigned char c = (unsigned char)s[k - 1]; size_t need = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
        if (n - (k - 1) < need) s[k - 1] = 0;
    }
    for (char *p = s; *p; p++) if ((unsigned char)*p < ' ' || *p == '~') *p = ' ';   // (the game's text codes)
    while (*s == ' ') memmove(s, s + 1, strlen(s));
    n = strlen(s); while (n && s[n - 1] == ' ') s[--n] = 0;
}
static int stations_of(const char *json, inet_st *out, int max) {
    const char *it = arr(json), *o; int n = 0;
    while ((o = json_next(&it)) && n < max) {
        inet_st *s = &out[n]; memset(s, 0, sizeof *s);
        json_get(o, "url_resolved", s->url, sizeof s->url);
        if (!s->url[0]) json_get(o, "url", s->url, sizeof s->url);
        if (strncasecmp(s->url, "http://", 7) && strncasecmp(s->url, "https://", 8)) continue;
        json_get(o, "stationuuid", s->uuid, sizeof s->uuid); json_get(o, "name", s->name, sizeof s->name);
        json_get(o, "countrycode", s->cc, sizeof s->cc); json_get(o, "codec", s->codec, sizeof s->codec);
        json_get(o, "favicon", s->favicon, sizeof s->favicon);
        const char *b = json_field(o, "bitrate"); s->kbps = (int)json_num(b);
        const char *h = json_field(o, "hls"); s->hls = h && (*h == '1' || *h == 't');
        whole_letters(s->name); if (!s->name[0]) continue;
        for (char *p = s->codec; *p; p++) *p = (char)toupper((unsigned char)*p);
        n++;
    }
    return n;
}
static void enc(char *o, size_t n, const char *s) {   // %-coded for a query
    size_t k = 0;
    for (; *s && k + 4 < n; s++) {
        unsigned char c = (unsigned char)*s;
        if (isalnum(c) || c == '-' || c == '_' || c == '.') o[k++] = (char)c; else k += (size_t)snprintf(o + k, n - k, "%%%02X", c);
    }
    o[k] = 0;
}
static int ccmp(const void *a, const void *b) { return atoi(((const choice *)b)->arg + 64 - 8) - atoi(((const choice *)a)->arg + 64 - 8); }
static void lookup(web *w, const char *req) {
    char path[512], why[64] = "", q[200]; http_resp r;
    int which = !strcmp(req, "genres") || !strcmp(req, "countries") ? 0 : 1;
    if (!g_srv_asked && strcmp(req, "fav")) more_servers(w);
    if (!strcmp(req, "fav")) {
        pthread_mutex_lock(&g_mu);
        memcpy(g_st, g_fav, (size_t)g_nfav * sizeof *g_st); g_h[1].n = g_nfav; g_h[1].state = L_READY; g_favs_shown = 1;
        snprintf(g_h[1].head, sizeof g_h[1].head, g_nfav ? "Favourites" : "No favourites yet: + on a station adds it");
        pthread_mutex_unlock(&g_mu); return;
    }
    if (!strcmp(req, "genres")) {
        pthread_mutex_lock(&g_mu);
        for (int i = 0; i < NGENRES; i++) { snprintf(g_ch[i].line1, sizeof g_ch[i].line1, "%s", GENRES[i][0]); g_ch[i].line2[0] = 0; snprintf(g_ch[i].arg, sizeof g_ch[i].arg, "tag %s", GENRES[i][1]); }
        g_h[0].n = NGENRES; g_h[0].state = L_READY; snprintf(g_h[0].head, sizeof g_h[0].head, "Genres");
        pthread_mutex_unlock(&g_mu); return;
    }
    if (which == 0) {   // countries, by stations: the United States first
        if (ask(w, "/json/countries?hidebroken=true", &r, 1 << 20, why, sizeof why)) goto fail;
        static choice c[MAXC + 50]; int n = 0; const char *it = arr(r.body), *o;
        while ((o = json_next(&it)) && n < MAXC + 50) {
            char name[96], cc[8]; long long k = json_num(json_field(o, "stationcount"));
            json_get(o, "name", name, sizeof name); json_get(o, "iso_3166_1", cc, sizeof cc);
            if (!name[0] || strlen(cc) != 2 || k < 1) continue;
            const char *nm = name;
            if (!strcmp(nm, "The United States Of America")) nm = "United States";
            else if (!strncmp(nm, "The United Kingdom", 18)) nm = "United Kingdom";
            else if (!strcmp(nm, "The Russian Federation")) nm = "Russia";
            else if (!strncmp(nm, "The ", 4)) nm += 4;
            snprintf(c[n].line1, sizeof c[n].line1, "%s", nm); whole_letters(c[n].line1);
            snprintf(c[n].line2, sizeof c[n].line2, "%lld station%s", k, k == 1 ? "" : "s");
            memset(c[n].arg, 0, sizeof c[n].arg); snprintf(c[n].arg, 56, "cc %s", cc); snprintf(c[n].arg + 56, 8, "%lld", k > 9999999 ? 9999999 : k);
            n++;
        }
        http_resp_free(&r);
        qsort(c, (size_t)n, sizeof c[0], ccmp);
        for (int i = 0; i < n; i++) if (!strcmp(c[i].arg, "cc US")) { choice us = c[i]; memmove(c + 1, c, (size_t)i * sizeof c[0]); c[0] = us; break; }
        if (n > MAXC) n = MAXC;
        pthread_mutex_lock(&g_mu);
        memcpy(g_ch, c, (size_t)n * sizeof c[0]); g_h[0].n = n; g_h[0].state = n ? L_READY : L_ERROR;
        snprintf(g_h[0].head, sizeof g_h[0].head, n ? "Countries" : "The directory listed no countries");
        pthread_mutex_unlock(&g_mu); return;
    }
    const char *a = strchr(req, ' '); enc(q, sizeof q, a ? a + 1 : "");
    const char *by = !strncmp(req, "tag", 3) ? "tag" : !strncmp(req, "cc", 2) ? "countrycode" : !strncmp(req, "name", 4) ? "name" : NULL;
    snprintf(path, sizeof path, "/json/stations/search?%s%s%s%sorder=clickcount&reverse=true&hidebroken=true&limit=%d",
             by ? by : "", by ? "=" : "", by ? q : "", by ? "&" : "", MAXS);
    if (ask(w, path, &r, 4 << 20, why, sizeof why)) goto fail;
    inet_st *tmp = malloc(MAXS * sizeof *tmp); int n = tmp ? stations_of(r.body, tmp, MAXS) : 0;
    http_resp_free(&r);
    pthread_mutex_lock(&g_mu);
    if (tmp) memcpy(g_st, tmp, (size_t)n * sizeof *tmp);
    g_h[1].n = n; g_h[1].state = L_READY; g_favs_shown = 0;
    if (!n) snprintf(g_h[1].head, sizeof g_h[1].head, "No stations found");
    pthread_mutex_unlock(&g_mu); free(tmp);
    if (g_log) g_log("inet: %s: %d stations", req, n);
    return;
fail:
    pthread_mutex_lock(&g_mu);
    g_h[which].n = 0; g_h[which].state = L_ERROR; snprintf(g_h[which].head, sizeof g_h[which].head, "The station directory isn't answering");
    pthread_mutex_unlock(&g_mu);
}
static void *thread(void *arg) {
    web *w = web_new(10000);
    pthread_mutex_lock(&g_mu);
    while (!g_quit) {
        if (g_req_seq == g_done_seq && !g_click[0]) { pthread_cond_wait(&g_cv, &g_mu); continue; }
        char req[128], click[40]; int seq = g_req_seq;
        snprintf(req, sizeof req, "%s", g_req); snprintf(click, sizeof click, "%s", g_click); g_click[0] = 0;
        int doreq = seq != g_done_seq;
        pthread_mutex_unlock(&g_mu);
        if (w && click[0]) {   // the directory counts what people play (its rules ask for it once per pick)
            http_resp r; char p[96], why[64]; snprintf(p, sizeof p, "/json/url/%s", click);
            if (!ask(w, p, &r, 64 * 1024, why, sizeof why)) http_resp_free(&r);
        }
        if (w && doreq) lookup(w, req);
        else if (doreq) { pthread_mutex_lock(&g_mu); g_h[1].state = g_h[0].state = L_ERROR; pthread_mutex_unlock(&g_mu); }
        pthread_mutex_lock(&g_mu);
        if (doreq) g_done_seq = seq;
    }
    pthread_mutex_unlock(&g_mu);
    web_free(w);
    return arg;
}

// ---- the outside
int inet_start(void (*log)(const char *, ...), const char *file) {
    g_log = log; snprintf(g_file, sizeof g_file, "%s", file);
    if (!g_st) g_st = calloc(MAXS, sizeof *g_st);
    if (!g_fav) g_fav = calloc(MAXF, sizeof *g_fav);
    if (!g_st || !g_fav) return -1;
    g_nfav = 0; g_have_last = 0; load();
    if (g_log) g_log("inet: %d favourites%s", g_nfav, g_have_last ? ", a last station" : "");
    g_quit = 0;
    pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 1024 * 1024);
    g_run = !pthread_create(&g_th, &at, thread, NULL);
    pthread_attr_destroy(&at);
    return g_run ? 0 : -1;
}
void inet_stop(void) {   // (waits for a lookup under way: up to the directory's timeout)
    if (!g_run) return;
    pthread_mutex_lock(&g_mu); g_quit = 1; pthread_cond_broadcast(&g_cv); pthread_mutex_unlock(&g_mu);
    pthread_join(g_th, NULL); g_run = 0;
}
int inet_find(const char *what) {
    int which = !strcmp(what, "genres") || !strcmp(what, "countries") ? 0 : 1;
    if (strcmp(what, "fav") && strcmp(what, "pop") && which != 0 && strncmp(what, "tag ", 4) && strncmp(what, "cc ", 3) && strncmp(what, "name ", 5)) return -1;
    pthread_mutex_lock(&g_mu);
    snprintf(g_req, sizeof g_req, "%s", what); g_req_seq++;
    g_h[which].state = L_LOADING; g_h[which].n = 0;
    const char *a = strchr(what, ' ');
    snprintf(g_h[which].head, sizeof g_h[which].head, "%s", !strcmp(what, "fav") ? "Favourites" : !strcmp(what, "pop") ? "Popular" :
             !strcmp(what, "genres") ? "Genres" : !strcmp(what, "countries") ? "Countries" : a ? a + 1 : what);
    if (!strncmp(what, "tag ", 4)) for (int i = 0; i < NGENRES; i++) if (!strcmp(GENRES[i][1], what + 4)) snprintf(g_h[1].head, sizeof g_h[1].head, "%s", GENRES[i][0]);
    if (!strncmp(what, "name ", 5)) snprintf(g_h[1].head, sizeof g_h[1].head, "\xe2\x80\x9c%.80s\xe2\x80\x9d", what + 5);
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
    return 0;
}
const char *inet_sub(const inet_st *s, char *o, size_t n) {
    char k[24] = "";
    if (s->kbps > 0) snprintf(k, sizeof k, " %dk", s->kbps);
    snprintf(o, n, "%s%s%s%s", s->cc[0] ? s->cc : "", s->cc[0] ? " \xc2\xb7 " : "", s->hls ? "HLS" : s->codec[0] && strcmp(s->codec, "UNKNOWN") ? s->codec : "Stream", s->hls ? "" : k);
    return o;
}
static int fav_at(const char *uuid) { for (int i = 0; i < g_nfav; i++) if (uuid[0] ? !strcmp(g_fav[i].uuid, uuid) : 0) return i; return -1; }
int inet_list(int which, int off, int n, char *out, size_t on) {
    if (which < 0 || which > 1 || on < 64) return 0;
    pthread_mutex_lock(&g_mu);
    list_head *h = &g_h[which];
    int m = snprintf(out, on, "%s %d\t%s", h->state == L_READY ? "ready" : h->state == L_LOADING ? "loading" : "error", h->n, h->head);
    for (int i = off; i >= 0 && i < off + n && i < h->n && (size_t)m < on - 1; i++) {
        char sub[48];
        if (which == 0) m += snprintf(out + m, on - (size_t)m, "\n%.60s\t%s\t>", g_ch[i].line1, g_ch[i].line2);
        else m += snprintf(out + m, on - (size_t)m, "\n%.60s\t%s\t%s%s", g_st[i].name, inet_sub(&g_st[i], sub, sizeof sub),
                           fav_at(g_st[i].uuid) >= 0 ? "*" : "", g_playing[0] && !strcmp(g_playing, g_st[i].uuid) ? "=" : "");
    }
    pthread_mutex_unlock(&g_mu);
    return m < (int)on ? m : (int)on - 1;
}
int inet_pick(int which, int i, inet_st *st) {
    char arg[64], head[96] = "";
    pthread_mutex_lock(&g_mu);
    int n = which >= 0 && which <= 1 ? g_h[which].n : 0, r = -1;
    if (i >= 0 && i < n) {
        if (which == 1) { *st = g_st[i]; r = 1; }
        else { snprintf(arg, sizeof arg, "%s", g_ch[i].arg); snprintf(head, sizeof head, "%s", g_ch[i].line1); r = 0; }
    }
    pthread_mutex_unlock(&g_mu);
    if (!r && !inet_find(arg)) { pthread_mutex_lock(&g_mu); if (g_h[1].state == L_LOADING) snprintf(g_h[1].head, sizeof g_h[1].head, "%s", head); pthread_mutex_unlock(&g_mu); }
    return r;
}
static int fav_toggle(const inet_st *s) {   // (g_mu held)
    int k = fav_at(s->uuid);
    if (k >= 0) { memmove(g_fav + k, g_fav + k + 1, (size_t)(g_nfav - k - 1) * sizeof *g_fav); g_nfav--; }
    else if (g_nfav < MAXF && s->uuid[0]) g_fav[g_nfav++] = *s;
    else return k >= 0 ? 0 : -1;
    if (g_favs_shown) { memcpy(g_st, g_fav, (size_t)g_nfav * sizeof *g_st); g_h[1].n = g_nfav; }
    save();
    if (g_log) g_log("inet: %s %s favourites (%d)", s->name, k >= 0 ? "out of" : "into", g_nfav);
    return k < 0;
}
int inet_fav(int i) {
    pthread_mutex_lock(&g_mu);
    int r = i >= 0 && i < g_h[1].n ? fav_toggle(&g_st[i]) : -1;
    pthread_mutex_unlock(&g_mu); return r;
}
int inet_fav_st(const inet_st *s) { pthread_mutex_lock(&g_mu); int r = fav_toggle(s); pthread_mutex_unlock(&g_mu); return r; }
int inet_is_fav(const char *uuid) { pthread_mutex_lock(&g_mu); int r = fav_at(uuid) >= 0; pthread_mutex_unlock(&g_mu); return r; }
int inet_fav_step(const char *uuid, int dir, inet_st *out) {
    pthread_mutex_lock(&g_mu);
    int r = -1;
    if (g_nfav) { int k = fav_at(uuid); k = k < 0 ? (dir > 0 ? 0 : g_nfav - 1) : (k + dir + g_nfav) % g_nfav; *out = g_fav[k]; r = 0; }
    pthread_mutex_unlock(&g_mu); return r;
}
int inet_last(inet_st *out) { pthread_mutex_lock(&g_mu); int r = g_have_last ? 0 : -1; if (!r) *out = g_last; pthread_mutex_unlock(&g_mu); return r; }
void inet_playing(const inet_st *s) {
    pthread_mutex_lock(&g_mu);
    if (!s) g_playing[0] = 0;
    else {
        snprintf(g_playing, sizeof g_playing, "%s", s->uuid);
        g_last = *s; g_have_last = 1; save();
        if (s->uuid[0]) { snprintf(g_click, sizeof g_click, "%s", s->uuid); pthread_cond_broadcast(&g_cv); }
    }
    pthread_mutex_unlock(&g_mu);
}

static uint8_t *inet_cover(const char *key, const char *album_key, size_t *len) {   // the cover thread: a station's logo
    web *w = key && !strncasecmp(key, "http", 4) ? web_new(8000) : NULL;   // ("-": none, the plain radio picture)
    http_resp r; uint8_t *b = NULL;
    if (w && web_get(w, key, NULL, &r, 2 << 20, NULL) == NET_OK) {
        if (r.status == 200 && r.len) { b = (uint8_t *)r.body; *len = r.len; free(r.headers); } else http_resp_free(&r);
    }
    web_free(w);
    return b;
}
const source src_inet = { "inet", "Internet radio", NULL, NULL, NULL, NULL, NULL, NULL, inet_cover, NULL };
