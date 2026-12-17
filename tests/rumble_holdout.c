// Holdout check of the bass rumble on real music with human kick labels (MDB Drums full mixes). See
// tests/rumble_holdout.md. It reuses tests/rumble_bench.c whole (mock clock, fake game_native, the player's feed
// timing and the bench's own scoring), so numbers here mean the same as the bench's; it only swaps main() for one
// that prints one JSON line per clip and path, with every hit latency and every false kick pulse time.
//
// Args: NAME PCM(s16le 48 kHz stereo) LABELS(kick onset seconds per line) [NAME PCM LABELS ...]
#define main rumble_bench_main
#include "rumble_bench.c"
#undef main

#define STRICT 0.050   // a second, stricter score: the pulse is felt within +-50 ms of the kick (the usual MIR window)

static void dump(const result *R, const song *s) {
    printf("{\"tag\":\"%s\",\"clip\":\"%s\",\"path\":\"%s\",\"secs\":%.3f,\"kicks\":%d,\"hit\":%d,\"strong_false\":%d,"
           "\"soft\":%d,\"pulses\":%d,\"cpu_feed_us_per_s\":%.1f,\"lat\":[",
           getenv("BENCH_TAG") ? getenv("BENCH_TAG") : "run", R->name, R->path == 2 ? "station" : "library", R->secs,
           R->nk, R->hit, R->strong_false, R->soft_extra, R->npulse, R->cpu_feed / R->secs * 1e6);
    for (int i = 0; i < R->hit; i++) printf("%s%.4f", i ? "," : "", R->lat[i]);
    // false kick pulses (felt time, seconds into the clip), and the strict-window rescore
    int *used = calloc(g_np + 1, sizeof(int)), shit = 0;
    for (int k = 0; k < s->nk; k++) {
        double on = T0 + s->kicks[k];
        for (int i = 0; i < g_np; i++) {
            double d = g_p[i].t + EFFECT - on;
            if (!used[i] && g_p[i].freq >= STRONG && d >= WIN_LO && d <= WIN_HI) { used[i] = 1; break; }
        }
    }
    printf("],\"false_at\":[");
    int nf = 0;
    for (int i = 0; i < g_np; i++)
        if (!used[i] && g_p[i].freq >= STRONG) printf("%s%.3f", nf++ ? "," : "", g_p[i].t + EFFECT - T0);
    memset(used, 0, (g_np + 1) * sizeof(int));
    for (int k = 0; k < s->nk; k++) {
        double on = T0 + s->kicks[k];
        for (int i = 0; i < g_np; i++) {
            double d = g_p[i].t + EFFECT - on;
            if (!used[i] && g_p[i].freq >= STRONG && fabs(d) <= STRICT) { used[i] = 1; shit++; break; }
        }
    }
    int strong = 0; for (int i = 0; i < g_np; i++) strong += g_p[i].freq >= STRONG;
    printf("],\"strict_hit\":%d,\"strong_pulses\":%d}\n", shit, strong);
    free(used);
}

int main(int argc, char **argv) {
#if defined(__SSE__)
    if (getenv("BENCH_FTZ") && *getenv("BENCH_FTZ") == '1') _mm_setcsr(_mm_getcsr() | 0x8040);
#endif
    long chunk_lib = 1024, chunk_st = 1600;   // same as rumble_bench.c
    if (rumble_start(NULL) || g_threads != 1 || !g_fn) { fprintf(stderr, "rumble_holdout: expected one shake thread from rumble_start\n"); return 2; }
    rumble_lead(150, 150);
    rumble_set(1, 100);
    for (int a = 1; a + 2 < argc; a += 3) {
        FILE *f = fopen(argv[a + 1], "rb"); if (!f) { perror(argv[a + 1]); return 1; }
        fseek(f, 0, SEEK_END); long bytes = ftell(f); fseek(f, 0, SEEK_SET);
        song *s = mk((double)(bytes / 4) / SR); int16_t *raw = malloc(bytes);
        if (fread(raw, 1, bytes, f) != (size_t)bytes) { fclose(f); return 1; }
        fclose(f);
        for (long i = 0; i < s->n; i++) { s->l[i] = raw[2 * i] / 32768.0f; s->r[i] = raw[2 * i + 1] / 32768.0f; }
        free(raw);
        FILE *lf = fopen(argv[a + 2], "r"); if (!lf) { perror(argv[a + 2]); return 1; }
        double v; while (fscanf(lf, "%lf", &v) == 1) {
            if (s->nk == 512) { fprintf(stderr, "rumble_holdout: %s has more than 512 kicks\n", argv[a]); return 1; }
            s->kicks[s->nk++] = v;
        }
        fclose(lf);
        for (int path = 0; path <= 2; path += 2) { result R; run(&R, argv[a], K_KICKS, s, path, path == 2 ? chunk_st : chunk_lib); dump(&R, s); }
        free(s->l); free(s->r); free(s);
    }
    if (g_badargs) fprintf(stderr, "rumble_holdout: %d native calls with fewer than 3 args were not counted\n", g_badargs);
    return 0;
}
