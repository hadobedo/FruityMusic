// dir.c - the station directory (src/inet/inet.c) against the real Radio Browser: each list loads, a station from each
// plays a second of sound, favourites survive a restart. Needs the internet: not part of make check.
// GPL-3.0-or-later (see LICENSE).
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "inet.h"
#include "live.h"
static int g_fail;
static void say(const char *fmt, ...) { va_list a; va_start(a, fmt); printf("  log: "); vprintf(fmt, a); printf("\n"); va_end(a); }
static int wait_list(int which, char *out, size_t n) {
    for (int i = 0; i < 300; i++) { inet_list(which, 0, 4, out, n); if (strncmp(out, "loading", 7)) return !strncmp(out, "ready", 5); usleep(50000); }
    return 0;
}
static void show_(const char *what, int which, int rows) {
    char out[1400];
    if (which >= 0 && inet_find(what)) { printf("%s: refused\n", what); g_fail++; return; }
    int ok = wait_list(which < 0 ? 1 : which, out, sizeof out);
    printf("== %s: %s\n%s\n", what, ok ? "ready" : "NOT READY", out);
    if (!ok || !strchr(out, '\n') != !rows) g_fail++;
}
#define show(w, x) show_(w, x, strstr(w, "zzzz") == NULL && (strcmp(w, "fav") || g_favs))
static int g_favs;
static void plays(int i) {
    inet_st st; if (inet_pick(1, i, &st) != 1) { printf("pick %d: none\n", i); g_fail++; return; }
    live *l = live_open(st.url, say); int16_t b[960]; long got = 0; char why[128] = "";
    for (int k = 0; k < 1000 && got < 48000; k++) { got += live_read(l, b, 480); if (live_state(l, why, sizeof why) == LIVE_FAILED) break; usleep(10000); }
    char info[96]; live_info(l, info, sizeof info); live_close(l);
    printf("   plays %s: %.1f s, %s %s\n", st.name, got / 48000.0, info, why);
    if (got < 48000) g_fail++;
}
int main(void) {
    remove("build/dir_test.txt");
    if (inet_start(say, "build/dir_test.txt")) return 2;
    show("pop", 1); plays(0);
    show("genres", 0);
    { char out[200]; inet_pick(0, 8, NULL); wait_list(1, out, sizeof out); printf("== genre 8 (Jazz):\n%s\n", out); plays(0); }
    show("countries", 0);
    { char out[400]; inet_find("countries"); wait_list(0, out, sizeof out); inet_pick(0, 0, NULL); wait_list(1, out, sizeof out); printf("== country 0:\n%s\n", out); if (strncmp(out, "ready 120\tUnited States", 23)) g_fail++; }
    show("cc GB", 1); plays(1);
    show("name bbc radio 6", 1);
    show("tag 80s", 1);
    show("name zzzzqqqxxnothing", 1);
    show("fav", 1);
    inet_find("pop"); { char o[200]; wait_list(1, o, sizeof o); }
    printf("fav 0: %d, fav 2: %d\n", inet_fav(0), inet_fav(2)); g_favs = 1;
    inet_stop();
    if (inet_start(say, "build/dir_test.txt")) return 2;
    show("fav", 1);
    { inet_st a, b; int r = inet_fav_step("", 1, &a) | inet_fav_step(a.uuid, 1, &b); printf("favourites step: %s -> %s\n", a.name, b.name); if (r || !strcmp(a.uuid, b.uuid)) g_fail++; }
    inet_stop();
    printf(g_fail ? "dir test: %d failed\n" : "dir test: passed\n", g_fail);
    return g_fail != 0;
}
