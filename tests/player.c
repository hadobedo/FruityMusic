// player.c - offline test of picking songs (src/main.c's player) against a fake music server, no PS5 needed:
//  - a picked song the server answers 404 for (its file was added again: a new id) is found again after the library
//    loads by itself, and plays; the song before plays on meanwhile
//  - a song that really won't open: a note, the song before plays on, nothing else starts in its place
//  - a queued one that won't open after a song ends: a note, then the play order goes on
//  - a run of them (an album): at most 5 tried, one note
//  - the phone's track / album numbers from before the reload still land on the same song, until it lists again
// The whole run is checked as one timeline of what the server saw (opens, 404s, loads) and the notes.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#define main fruitymusic_main
#include "../src/main.c"
#undef main

// ---- the fake server. V1: what FruityMusic loaded at start. V2: "Top Down" added again (a new id, a second longer)
// and a new album "Aardvark" (first by name, first in the list: every album and track number moves)
struct ft { const char *key, *album_key, *title, *artist, *album; int no, secs; };
#define BROKEN(n) { "b" #n, "brk", "Broken " #n, "Band", "Broken", n, 3 }
static const struct ft V1[] = {
    { "a1", "alp", "Song A", "Artist A", "Alpha", 1, 0 },   // plays on (no length: endless)
    { "a2", "alp", "Song B", "Artist A", "Alpha", 2, 3 },
    BROKEN(1), BROKEN(2), BROKEN(3), BROKEN(4), BROKEN(5), BROKEN(6),
    { "top-old", "omb", "Top Down", "Swizz Beatz", "One Man Band Man", 1, 4 },
    { "other", "omb", "Other", "Swizz Beatz", "One Man Band Man", 2, 3 },
}, V2[] = {
    { "aard", "aar", "Aardvark", "Zed", "Aardvark", 1, 3 },
    { "a1", "alp", "Song A", "Artist A", "Alpha", 1, 0 },
    { "a2", "alp", "Song B", "Artist A", "Alpha", 2, 3 },
    BROKEN(1), BROKEN(2), BROKEN(3), BROKEN(4), BROKEN(5), BROKEN(6),
    { "top-new", "omb", "Top Down", "Swizz Beatz", "One Man Band Man", 1, 5 },
    { "other", "omb", "Other", "Swizz Beatz", "One Man Band Man", 2, 3 },
};
static int g_ver = 1;   // the server's library now

// the timeline: "open:<key>", "404:<key>", "end:<key>", "load:<ver>", "note:<text>"
static char g_ev[200][120]; static int g_nev;
static pthread_mutex_t g_ev_mx = PTHREAD_MUTEX_INITIALIZER;
static void ev(const char *fmt, ...) {
    pthread_mutex_lock(&g_ev_mx);
    va_list a; va_start(a, fmt);
    if (g_nev < 200) vsnprintf(g_ev[g_nev++], sizeof g_ev[0], fmt, a);
    va_end(a);
    pthread_mutex_unlock(&g_ev_mx);
}
static int ev_count(const char *e) {
    int n = 0;
    pthread_mutex_lock(&g_ev_mx);
    for (int i = 0; i < g_nev; i++) n += !strcmp(g_ev[i], e);
    pthread_mutex_unlock(&g_ev_mx);
    return n;
}

static int f_load(src_log_fn log, const char *login, src_add_fn add, void *ud, int max) {
    const struct ft *v = g_ver == 1 ? V1 : V2; int n = g_ver == 1 ? (int)(sizeof V1 / sizeof V1[0]) : (int)(sizeof V2 / sizeof V2[0]);
    ev("load:%d", g_ver);
    for (int i = 0; i < n && i < max; i++) {
        src_item it = { v[i].key, v[i].album_key, v[i].title, v[i].artist, v[i].album, v[i].no, v[i].secs };
        if (add(&it, ud)) break;
    }
    return n;
}
static const char *f_status(void) { return "ok fake"; }
struct fh { char key[32]; long left; };
static long g_reads;   // reads of the song open now
static void *f_open(const char *key, int start_s, char *why, int wn) {
    const struct ft *v = g_ver == 1 ? V1 : V2; int n = g_ver == 1 ? (int)(sizeof V1 / sizeof V1[0]) : (int)(sizeof V2 / sizeof V2[0]);
    int k = 0;
    while (k < n && strcmp(v[k].key, key)) k++;
    if (k == n || key[0] == 'b' || !strcmp(key, "other")) { ev("404:%s", key); snprintf(why, (size_t)wn, "HTTP 404 "); return NULL; }
    struct fh *h = calloc(1, sizeof *h);
    snprintf(h->key, sizeof h->key, "%s", key);
    h->left = v[k].secs ? (long)v[k].secs * RATE : -1;
    g_reads = 0;
    ev("open:%s", key);
    return h;
}
static long f_read(void *p, int16_t *out, long frames) {
    struct fh *h = p;
    if (h->left < 0) { usleep(1000); g_reads++; memset(out, 0, (size_t)frames * 4); return frames; }   // endless, slowly
    if (!h->left) { ev("end:%s", h->key); h->left = -2; return 0; }
    if (h->left == -2) return 0;
    long k = frames < h->left ? frames : h->left;
    usleep(1000); memset(out, 0, (size_t)k * 4); h->left -= k; g_reads++;   // (paced: a whole song read at once ends it before a command can come)
    return k;
}
static void f_info(void *h, char *out, int n) { snprintf(out, (size_t)n, "fake"); }
static void f_close(void *h) { free(h); }
static const source src_fake = { "fake", "Fake", f_load, f_status, f_open, f_read, f_info, f_close, NULL, NULL };

// what main.c links against besides the stubs (player_stubs.c)
const source src_jellyfin = { .id = "jellyfin-unused", .name = "Jellyfin" }, src_plex = { .id = "plex-unused", .name = "Plex" };
const source *const g_sources[] = { &src_fake, NULL };
const source *src_by_id(const char *id, size_t n) { return n == 4 && !strncmp(id, "fake", 4) ? &src_fake : NULL; }
const char *jf_status(void) { return "ok fake"; }
int jf_error(const char *reason) { return -1; }
void jf_wipe(void *buf, size_t n) { memset(buf, 0, n); }
int sceKernelSendNotificationRequest(int x, struct notify_req *r, size_t n, int y) { ev("note:%s", r->message); return 0; }

// ---- the phone: one command at a time, each once its moment has come
static int g_step; static double g_step_t;
static int notes(void) { int n = 0; pthread_mutex_lock(&g_ev_mx); for (int i = 0; i < g_nev; i++) n += !strncmp(g_ev[i], "note:", 5); pthread_mutex_unlock(&g_ev_mx); return n; }
static const char *go(int step, const char *cmd) { g_step = step; g_step_t = now_s(); return cmd; }
static void dump(void) { for (int i = 0; i < g_nev; i++) fprintf(stderr, "  %s\n", g_ev[i]); }
static const char *fm_test_cmd(void) {
    if (!g_step_t) g_step_t = now_s();
    if (now_s() - g_step_t > 20) { fprintf(stderr, "player test: stuck at step %d; so far:\n", g_step); dump(); exit(1); }
    switch (g_step) {
    case 0: if (g_reads >= 20) return go(1, "play 9");   // Other: 404, and still 404 after the reload
        break;
    case 1: if (notes() == 1) { g_ver = 2; g_bg_at = -1e9; return go(2, "playalbum 2 0"); }   // Top Down added again on the server
        break;
    case 2: if (ev_count("open:a2")) return go(3, "play 0");   // V1's track 0 (Song A), now track 1
        break;
    case 3: if (ev_count("open:a1") == 2 && g_reads >= 20) return go(4, "albums 0 8");   // the phone lists again
        break;
    case 4: return go(5, "playalbum 2 0");   // V2's album 2: Broken, six songs that won't open
    case 5: if (notes() == 3) return go(6, "upnext 0 8");
        break;
    case 6: return go(7, "enqueue 10");   // Other, queued, then next (as in the log: enqueuealbum, next)
    case 7: return go(8, "next");
    case 8: if (notes() == 5) return go(9, "stop");
        break;
    }
    return NULL;
}

int main(void) {
    mkdir(DATA_DIR, 0777);
    g_logf = fopen(LOG_FILE, "w");
    snprintf(g_srcs, sizeof g_srcs, "fake");
    g_shuffle = 0; g_user_pause = g_paused = 0;
    g_t = calloc(MAXT, sizeof *g_t);
    g_nt = load_library(g_t, NULL, NULL, g_src_n);
    build_index(); set_order(0, -1);
    int c = player_loop();
    static const char *const want[] = {
        "load:1", "open:a1",
        // play 9 (Other): 404, the library again, still 404: a note, Song A plays on
        "404:other", "load:1", "404:other", "note:Couldn't play Other",
        // playalbum 2 0 (One Man Band Man, from the phone's list): 404, the library again, Top Down under its new id
        "404:top-old", "load:2", "open:top-new", "end:top-new",
        // the album's next (Other) after it ends: a note (no second reload within a minute), the order goes on
        "404:other", "note:Couldn't play Other", "open:a2",
        // play 0: the phone's old number for Song A
        "open:a1",
        // after the phone listed again, playalbum 2 0 is Broken: five tried, one note, Song A plays on
        "404:b1", "404:b2", "404:b3", "404:b4", "404:b5", "note:Couldn't play Broken 1 or the next 4 songs",
        // enqueue + next: a note, Song A plays on
        "note:Queued: Swizz Beatz - Other", "404:other", "note:Couldn't play Other",
    };
    int n = (int)(sizeof want / sizeof want[0]), bad = c != C_STOP || g_nev != n;
    for (int i = 0; i < n && !bad; i++) bad = strcmp(g_ev[i], want[i]) != 0;
    // the log says what happened, for the radio.log reader
    fflush(g_logf);
    static char log[1 << 16]; FILE *f = fopen(LOG_FILE, "r"); size_t ln = f ? fread(log, 1, sizeof log - 1, f) : 0; if (f) fclose(f); log[ln] = 0;
    static const char *const lines[] = {
        "track 9 (fake other): cannot open: HTTP 404",
        "reload: a track isn't on the server under its id: loading the library again (the music plays on)",
        "track found again: Swizz Beatz - Top Down is track 9 (fake top-new), trying it once more",
        "reload (by itself): 10 -> 11 tracks, playing track 1",
        "play track 0: track 1 since the reload",
        "pick: 5 songs in a row won't open, stopped trying",
        "pick: nothing opened: the song playing goes on",
        "NOTE Couldn't play Top Down",   // (must NOT be there: it played)
    };
    for (int i = 0; i < 8; i++) if (!strstr(log, lines[i]) != (i == 7)) { fprintf(stderr, "player test: radio.log %s \"%s\"\n", i == 7 ? "has" : "lacks", lines[i]); bad = 1; }
    if (g_nq) { fprintf(stderr, "player test: %d left in the queue\n", g_nq); bad = 1; }
    // live radio heard again (a pause, the radio off, a blip): your picked song plays on; a song of the live radio's
    // own joins what's on now
    g_live = 1; live_fill("test"); g_cur_open = 0;
    g_cur_pick = 1; if (live_join() != C_NONE) { fprintf(stderr, "player test: heard again, the live radio replaced your pick\n"); bad = 1; }
    g_cur_pick = 0; if (live_join() != C_JUMP) { fprintf(stderr, "player test: heard again, the live radio didn't join what's on now\n"); bad = 1; }
    g_live = 0;
    if (bad) { fprintf(stderr, "player test: FAILED (stop %d); the timeline:\n", c); dump(); fprintf(stderr, "radio.log: %s\n", LOG_FILE); return 1; }
    printf("player test: ok (%d events)\n", g_nev);
    return 0;
}
