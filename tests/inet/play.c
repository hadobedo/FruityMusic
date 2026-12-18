// play.c - one station on the PC, in real time: play <url> <seconds> [out.wav]. Prints its state and song titles as
// they change, then what it got: seconds of sound, times it ran dry, connections lost. Exit 0: it played.
// GPL-3.0-or-later (see LICENSE).
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "live.h"

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static double g_t0;
static void lg(const char *fmt, ...) {
    va_list a; va_start(a, fmt); fprintf(stderr, "[%6.1f] ", now() - g_t0); vfprintf(stderr, fmt, a); fputc('\n', stderr); va_end(a);
}
static void wav_head(FILE *f, long frames) {
    unsigned d = (unsigned)frames * 4, h[11] = {0};
    memcpy(h, "RIFF", 4); h[1] = 36 + d; memcpy(h + 2, "WAVEfmt ", 8); h[4] = 16; h[5] = 1 | 2 << 16; h[6] = 48000; h[7] = 48000 * 4; h[8] = 4 | 16 << 16;
    memcpy(h + 9, "data", 4); h[10] = d; fseek(f, 0, SEEK_SET); fwrite(h, 4, 11, f);
}
int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "play <url> <seconds> [out.wav]\n"); return 2; }
    g_t0 = now(); double secs = atof(argv[2]);
    FILE *w = argc > 3 ? fopen(argv[3], "wb") : NULL; if (w) wav_head(w, 0);
    live *l = live_open(argv[1], lg); if (!l) return 1;
    static int16_t buf[480 * 2]; long heard = 0, total = 0, first = -1; int st = -1, ts = 0; char why[128], t[200];
    double next = now();
    while (now() - g_t0 < secs) {
        long k = live_read(l, buf, 480); heard += k; total += 480;
        if (k && first < 0) { first = total; lg("first sound after %.1f s", now() - g_t0); }
        if (w) fwrite(buf, 4, 480, w);
        int s = live_state(l, why, sizeof why);
        if (s != st) { static const char *N[] = { "connecting", "playing", "trying again", "failed" }; lg("state: %s%s%s", N[s], why[0] ? ": " : "", why); st = s; }
        int q = live_title(l, t, sizeof t); if (q != ts) { ts = q; lg("title: %s", t); }
        if (s == LIVE_FAILED) break;
        next += 0.01; double d = next - now(); if (d > 0) usleep((useconds_t)(d * 1e6));
    }
    live_stats x; live_stat(l, &x); live_info(l, t, sizeof t);
    printf("RESULT sound %.1f s of %.1f s, first after %.1f s, dry %ld, drops %ld, ahead %.1f s, %s\n",
           heard / 48000.0, total / 48000.0, first < 0 ? -1 : first / 48000.0, x.dry, x.drops, x.ahead, t);
    live_close(l);
    for (int i = 0; i < 300 && live_threads(); i++) usleep(10000);
    if (w) { wav_head(w, total); fclose(w); }
    return heard > 0 ? 0 : 1;
}
