// Offline benchmark for the bass rumble (src/radio/rumble.c): kick detection and pulse timing on labelled audio.
// The rumble.c under test is built with tests/rumble_bench_shim.h, so its clock is a mock clock, its shake thread
// runs here one tick at a time, and game_native is a fake controller that only records the calls. See
// tests/rumble_bench.md. Build and run: tests/rumble_bench.sh
#include <math.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pthread.h>
#include <unistd.h>
#include "rumble.h"
#if defined(__SSE__)
#include <xmmintrin.h>
#endif

#define SR       48000
#define T0       1000.0     // mock time of the first sample being heard
#define EFFECT   0.035      // a native call takes effect about one script frame later (the call time + this)
#define WIN_LO  -0.050      // a pulse counts for a kick if it takes effect from 50 ms early ...
#define WIN_HI   0.120      // ... to 120 ms late
#define STRONG   80         // a pulse this strong or more (of 256) is a kick-style pulse (strength 100 %)

// ---- mock clock, sleeps, thread ----
static double g_now = T0 - 1;
static double g_end;
static jmp_buf g_jb;
static void *(*g_fn)(void *); static void *g_arg; static int g_threads;
static double cpu_now(void) { struct timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static double g_cpu_mark, g_cpu_thread, g_cpu_feed;
static void pump(void);

int bench_clock_gettime(clockid_t id, struct timespec *t) {
    (void)id; t->tv_sec = (time_t)g_now; t->tv_nsec = (long)((g_now - (double)t->tv_sec) * 1e9); return 0;
}
static int advance(double dt) {
    g_cpu_thread += cpu_now() - g_cpu_mark;
    g_now += dt > 0 ? dt : 0.001;
    pump();
    if (g_now >= g_end) longjmp(g_jb, 1);
    g_cpu_mark = cpu_now();
    return 0;
}
int bench_usleep(useconds_t us) { return advance(us / 1e6); }
unsigned bench_sleep(unsigned s) { advance(s); return 0; }
int bench_nanosleep(const struct timespec *r, struct timespec *rem) { (void)rem; return advance(r->tv_sec + r->tv_nsec / 1e9); }
int bench_clock_nanosleep(clockid_t id, int flags, const struct timespec *r, struct timespec *rem) {
    (void)id; (void)rem;
    double d = r->tv_sec + r->tv_nsec / 1e9;
    return advance(flags & TIMER_ABSTIME ? d - g_now : d);
}
int bench_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg) {
    (void)a; g_fn = fn; g_arg = arg; g_threads++; memset(t, 0, sizeof *t); return 0;
}
int bench_pthread_detach(pthread_t t) { (void)t; return 0; }

// ---- fake controller ----
typedef struct { double t; int ms, freq; } pulse;
static pulse *g_p; static int g_np, g_capp, g_badargs;
int game_native(uint64_t fn, int argc, const uint64_t *args, uint64_t ret[3]) {
    (void)fn; if (ret) ret[0] = ret[1] = ret[2] = 0;
    if (argc < 3) { g_badargs++; return 0; }
    if (g_np == g_capp) { g_capp = g_capp ? 2 * g_capp : 1024; g_p = realloc(g_p, g_capp * sizeof *g_p); }
    g_p[g_np++] = (pulse){ g_now, (int)args[1], (int)args[2] };
    return 0;
}

// ---- audio feed (the player handing PCM over) ----
static const int16_t *g_pcm; static long g_n, g_chunk, g_k; static int g_path; static double g_lead;
static double feed_time(long k) {   // heard time - lead (library: queued ahead); station: once that chunk has played
    long a = k * g_chunk, b = a + g_chunk < g_n ? a + g_chunk : g_n;
    return g_path == 2 ? T0 + (double)b / SR : T0 + (double)a / SR - g_lead;
}
static void pump(void) {
    double now = g_now;
    while (g_k * g_chunk < g_n && feed_time(g_k) <= now) {
        long a = g_k * g_chunk, m = a + g_chunk < g_n ? g_chunk : g_n - a;
        g_now = feed_time(g_k);   // the audio callback happens at its own time, not at the next tick
        double c = cpu_now();
        rumble_feed(g_path, g_pcm + 2 * a, m);
        g_cpu_feed += cpu_now() - c;
        g_k++;
    }
    g_now = now;
}

// ---- synthesis ----
typedef struct { float *l, *r; long n; double kicks[512]; int nk; double span[64][2]; int ns; double quiet_from; } song;
static uint32_t rng = 1;
static float noise(void) { rng = rng * 1664525u + 1013904223u; return (rng >> 8) / 8388608.0f - 1.0f; }
static song *mk(double secs) {
    song *s = calloc(1, sizeof *s); s->n = (long)(secs * SR);
    s->l = calloc(s->n, sizeof(float)); s->r = calloc(s->n, sizeof(float)); s->quiet_from = -1; return s;
}
static void put(song *s, long i, float l, float r) { if (i >= 0 && i < s->n) { s->l[i] += l; s->r[i] += r; } }
static void kick(song *s, double t, float g, float pl, float pr, int label) {   // pitch-swept sine, short click
    double ph = 0; long i0 = (long)(t * SR);
    for (long i = 0; i < SR * 4 / 10; i++) {
        double tt = (double)i / SR, f = 48 + 110 * exp(-tt / 0.035);
        ph += 2 * M_PI * f / SR;
        float y = g * (float)(sin(ph) * exp(-tt / 0.22) * fmin(1, tt / 0.002));
        if (i < SR / 500) y += g * 0.3f * noise();
        put(s, i0 + i, y * pl, y * pr);
    }
    if (label && s->nk < 512) s->kicks[s->nk++] = t;
}
static void hat(song *s, double t, float g) {
    long i0 = (long)(t * SR); float prev = 0;
    for (long i = 0; i < SR * 3 / 100; i++) { float x = noise(), y = (x - prev) * g * expf(-(float)i / (SR * 0.008f)); prev = x; put(s, i0 + i, y, y); }
}
static void bass(song *s, double t, double dur, double f, float g, double atk, int harm, int span) {   // a held note
    long i0 = (long)(t * SR), n = (long)(dur * SR); double ph = 0;
    for (long i = 0; i < n; i++) {
        double tt = (double)i / SR, e = fmin(1, tt / atk) * fmin(1, (dur - tt) / 0.03);
        ph += 2 * M_PI * f / SR;
        double y = sin(ph); for (int h = 2; h <= harm; h++) y += sin(h * ph) / (h * 1.5);
        float v = (float)(g * e * y); put(s, i0 + i, v, v);
    }
    if (span && s->ns < 64) { s->span[s->ns][0] = t; s->span[s->ns][1] = t + dur; s->ns++; }
}
static void voice(song *s, double t, double dur, double f0, float g) {   // a sung syllable: harmonics through formants
    static const double F[4][3] = { {700, 1220, 2600}, {300, 2300, 3000}, {500, 900, 2500}, {400, 2000, 2550} };
    const double *fm = F[(int)(t * 7) & 3];
    long i0 = (long)(t * SR), n = (long)(dur * SR); double ph = 0;
    for (long i = 0; i < n; i++) {
        double tt = (double)i / SR, f = f0 * (1 + 0.012 * sin(2 * M_PI * 5.5 * tt)) * (1 + 0.04 * fmin(1, tt / 0.08) - 0.04);
        double e = fmin(1, tt / 0.012) * fmin(1, (dur - tt) / 0.05), y = 0;
        ph += 2 * M_PI * f / SR;
        for (int h = 1; h * f < 4500; h++) {
            double hf = h * f, a = 0.25 / h;
            for (int k = 0; k < 3; k++) a += exp(-pow((hf - fm[k]) / 120, 2)) / (k + 1);
            y += a * sin(h * ph);
        }
        float v = (float)(g * e * y * 0.35); put(s, i0 + i, v, v);
    }
}
static void scale(song *s, double from, double to, float g) {
    for (long i = (long)(from * SR); i < (long)(to * SR) && i < s->n; i++) { s->l[i] *= g; s->r[i] *= g; }
}
static int16_t *pcm16(const song *s) {
    int16_t *p = malloc(4 * s->n);
    for (long i = 0; i < s->n; i++) {
        float l = fmaxf(-1, fminf(1, s->l[i])), r = fmaxf(-1, fminf(1, s->r[i]));
        p[2 * i] = (int16_t)lrintf(l * 32767); p[2 * i + 1] = (int16_t)lrintf(r * 32767);
    }
    return p;
}

enum { K_KICKS, K_NONE, K_PROXY };
static song *build(const char *name, int *kind) {
    song *s; double b; rng = 12345; *kind = K_KICKS;
    if (!strcmp(name, "kick_120")) {   // four on the floor with hats
        s = mk(12); b = 0.5;
        for (double t = 0.25; t < 11.6; t += b) { kick(s, t, 0.8f, 1, 1, 1); hat(s, t + b / 2, 0.25f); }
    } else if (!strcmp(name, "kick_bassline")) {   // house: kicks, an off-beat plucked bass (its notes are not kicks)
        s = mk(12); b = 60.0 / 124;
        for (double t = 0.25; t < 11.6; t += b) { kick(s, t, 0.7f, 1, 1, 1); bass(s, t + b / 2, b * 0.45, 55 * (1 + ((int)(t / b) & 1) * 0.5), 0.35f, 0.004, 4, 0); hat(s, t + b / 2, 0.2f); }
    } else if (!strcmp(name, "sustained_808")) {   // long sub notes, soft attacks, no drums
        static const double f[] = { 41.2, 49.0, 55.0, 36.7, 43.65, 49.0 };
        s = mk(12); *kind = K_NONE;
        for (int i = 0; i < 6; i++) bass(s, 0.25 + i * 1.9, 1.8, f[i], 0.6f, 0.04, 2, 1);
    } else if (!strcmp(name, "trap_808_kick")) {   // kicks over a held 808 (the 808 notes start with the kicks on 1)
        s = mk(12); b = 60.0 / 140;
        for (int bar = 0; bar < 6; bar++) {
            double t0 = 0.25 + bar * 4 * b;
            bass(s, t0, 4 * b - 0.02, bar & 1 ? 43.65 : 55, 0.4f, 0.01, 2, 1);
            kick(s, t0, 0.7f, 1, 1, 1); kick(s, t0 + 1.5 * b, 0.7f, 1, 1, 1); kick(s, t0 + 2.5 * b, 0.7f, 1, 1, 1);
            for (int h = 0; h < 8; h++) hat(s, t0 + h * b / 2, 0.15f);
        }
    } else if (!strcmp(name, "quiet_-30dB")) {   // a very quiet master, then 3 s of silence
        s = build("kick_120", kind); scale(s, 0, 12, 0.0316f);
        song *t = mk(15); memcpy(t->l, s->l, s->n * 4); memcpy(t->r, s->r, s->n * 4);
        memcpy(t->kicks, s->kicks, sizeof s->kicks); t->nk = s->nk; t->quiet_from = 12; return t;
    } else if (!strcmp(name, "loud_then_quiet")) {   // 4 s loud, then the same 18 dB quieter (a breakdown, a quiet song next)
        s = build("kick_120", kind); scale(s, 4, 12, 0.125f);
    } else if (!strcmp(name, "vocals")) {   // a male-range sung line, no drums: every kick-style pulse is false
        s = mk(12); *kind = K_NONE;
        static const double f[] = { 98, 110, 123, 131, 147, 165, 110, 98 };
        for (int i = 0; i < 30; i++) voice(s, 0.25 + i * 0.38, 0.22 + (i % 3) * 0.06, f[i % 8], 0.5f);
    } else if (!strcmp(name, "stereo_left_only")) {   // kicks hard left
        s = mk(12); for (double t = 0.25; t < 11.6; t += 0.5) kick(s, t, 0.8f, 1, 0, 1);
    } else if (!strcmp(name, "stereo_antiphase")) {   // kicks with R inverted (cancels in mono: rare in real mixes)
        s = mk(12); for (double t = 0.25; t < 11.6; t += 0.5) kick(s, t, 0.8f, 1, -1, 1);
    } else if (!strcmp(name, "fast_174")) {   // drum & bass: kicks on 8ths at 174 BPM (172 ms)
        s = mk(12); b = 60.0 / 174 / 2;
        for (double t = 0.25; t < 11.6; t += b) kick(s, t, 0.7f, 1, 1, 1);
    } else if (!strcmp(name, "fast_doubles")) {   // double kicks 100 ms apart, then 16th-note rolls at 140 BPM (107 ms)
        s = mk(12); b = 60.0 / 140;
        for (double t = 0.25; t < 5.8; t += 2 * b) { kick(s, t, 0.7f, 1, 1, 1); kick(s, t + 0.1, 0.7f, 1, 1, 1); }
        for (double t = 6.0; t < 11.6; t += b / 4) kick(s, t, 0.7f, 1, 1, 1);
    } else return NULL;
    return s;
}

// ---- scoring ----
typedef struct { const char *name; int path, kind, nk, hit, strong_false, soft_extra, miss_run, npulse; double lat[512], cov, silence_pulses, secs, cpu_feed, cpu_thread; } result;
static int dcmp(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }

static void score(result *R, const song *s, int n_pcm_frames) {
    int *used = calloc(g_np + 1, sizeof(int));
    R->nk = s->nk; R->npulse = g_np; R->secs = (double)n_pcm_frames / SR;
    int run = 0;
    for (int k = 0; k < s->nk; k++) {
        double on = T0 + s->kicks[k]; int best = -1;
        for (int i = 0; i < g_np; i++) {
            double d = g_p[i].t + EFFECT - on;
            if (!used[i] && g_p[i].freq >= STRONG && d >= WIN_LO && d <= WIN_HI) { best = i; break; }   // kick-style pulses only
        }
        if (best >= 0) { used[best] = 1; R->lat[R->hit++] = g_p[best].t + EFFECT - on; run = 0; }
        else if (++run > R->miss_run) R->miss_run = run;
    }
    for (int i = 0; i < g_np; i++) if (!used[i]) {
        if (g_p[i].freq >= STRONG) R->strong_false++; else R->soft_extra++;
        if (s->quiet_from >= 0 && g_p[i].t + EFFECT >= T0 + s->quiet_from + 0.3) R->silence_pulses++;
    }
    if (s->ns) {   // share of the held-bass time with the pad shaking
        long in = 0, on = 0;
        for (int j = 0; j < s->ns; j++) for (double t = s->span[j][0]; t < s->span[j][1]; t += 0.005) {
            in++; double tt = T0 + t;
            for (int i = 0; i < g_np; i++) { double a = g_p[i].t + EFFECT; if (tt >= a && tt < a + g_p[i].ms / 1000.0) { on++; break; } }
        }
        R->cov = in ? (double)on / in : 0;
    } else R->cov = -1;
    qsort(R->lat, R->hit, sizeof(double), dcmp);
    free(used);
}

static void run(result *R, const char *name, int kind, song *s, int path, long chunk) {
    int16_t *p = pcm16(s);
    rumble_active(RUMBLE_OFF); rumble_flush();
    rumble_active(path == 2 ? RUMBLE_STATION : RUMBLE_LIBRARY);
    g_pcm = p; g_n = s->n; g_chunk = chunk; g_k = 0; g_path = path; g_lead = path == 2 ? 0 : 0.150;
    g_np = 0; g_cpu_feed = g_cpu_thread = 0;
    g_now = T0 - 1; g_end = T0 + (double)s->n / SR + 0.5;
    if (!setjmp(g_jb)) { g_cpu_mark = cpu_now(); g_fn(g_arg); fprintf(stderr, "rumble_bench: the shake thread returned\n"); exit(2); }
    memset(R, 0, sizeof *R); R->name = name; R->path = path; R->kind = kind;
    score(R, s, (int)s->n);
    R->cpu_feed = g_cpu_feed; R->cpu_thread = g_cpu_thread;
    g_now += 2;   // quiet between cases
    free(p);
}

static void print(const result *R, const char *tag) {
    double mins = R->secs / 60, med = R->hit ? R->lat[R->hit / 2] : NAN, p90 = R->hit ? R->lat[(int)(R->hit * 0.9)] : NAN, mx = R->hit ? R->lat[R->hit - 1] : NAN;
    char rec[16] = "-"; if (R->kind != K_NONE && R->nk) snprintf(rec, sizeof rec, "%.0f%%", 100.0 * R->hit / R->nk);
    char cov[16] = "-"; if (R->cov >= 0) snprintf(cov, sizeof cov, "%.0f%%", 100 * R->cov);
    char prec[16] = "-"; if (R->hit + R->strong_false) snprintf(prec, sizeof prec, "%.0f%%", 100.0 * R->hit / (R->hit + R->strong_false));
    char sil[16] = "-"; if (R->silence_pulses || !strcmp(R->name, "quiet_-30dB")) snprintf(sil, sizeof sil, "%.0f", R->silence_pulses);
    printf("%s\t%s\t%s\t%d/%d\t%s\t%s\t%.0f\t%.0f\t%.0f\t%.1f\t%.1f\t%d\t%s\t%s\t%.1f\t%.1f\t%d\t%.1f\n", tag, R->name, R->path == 2 ? "station" : "library",
           R->hit, R->nk, rec, prec, med * 1000, p90 * 1000, mx * 1000, R->strong_false / mins, R->soft_extra / mins, R->miss_run, cov, sil,
           R->cpu_feed / R->secs * 1e6, R->cpu_thread / R->secs * 1e6, R->npulse, R->secs);
}

static double *read_labels(const char *path, int *n) {
    static double v[512]; *n = 0; FILE *f = fopen(path, "r"); if (!f) return v;
    while (*n < 512 && fscanf(f, "%lf", &v[*n]) == 1) (*n)++;
    fclose(f); return v;
}

int main(int argc, char **argv) {
    const char *tag = getenv("BENCH_TAG") ? getenv("BENCH_TAG") : "run";
#if defined(__SSE__)
    if (getenv("BENCH_FTZ") && *getenv("BENCH_FTZ") == '1') _mm_setcsr(_mm_getcsr() | 0x8040);   // denormals as zero (CPU check)
#endif
    long chunk_lib = 1024, chunk_st = 1600;   // ~21 ms ring writes in the car, ~33 ms station polls (assumed)
    if (rumble_start(NULL) || g_threads != 1 || !g_fn) { fprintf(stderr, "rumble_bench: expected one shake thread from rumble_start\n"); return 2; }
    rumble_lead(150, 150);
    rumble_set(1, 100);
    printf("tag\tcase\tpath\thit\trecall\tprecision\tlat_med_ms\tlat_p90_ms\tlat_max_ms\tstrong_false_per_min\tsoft_extra_per_min\tmax_missed_run\theld_cover\tpulses_in_silence\tcpu_feed_us_per_s\tcpu_thread_us_per_s\tpulses\tsecs\n");
    static const char *cases[] = { "kick_120", "kick_bassline", "sustained_808", "trap_808_kick", "quiet_-30dB", "loud_then_quiet",
                                   "vocals", "stereo_left_only", "stereo_antiphase", "fast_174", "fast_doubles" };
    int only_files = argc > 1 && !strcmp(argv[1], "--files");
    for (int c = 0; !only_files && c < (int)(sizeof cases / sizeof *cases); c++)
        for (int path = 0; path <= 2; path += 2) {
            int kind; song *s = build(cases[c], &kind); result R;
            run(&R, cases[c], kind, s, path, path == 2 ? chunk_st : chunk_lib); print(&R, tag);
            free(s->l); free(s->r); free(s);
        }
    // Real audio: NAME PCM(s16le 48 kHz stereo) KIND(kicks|none|proxy) LABELS(onset seconds per line, or -)
    for (int a = only_files ? 2 : 1; a + 3 < argc; a += 4) {
        FILE *f = fopen(argv[a + 1], "rb"); if (!f) { perror(argv[a + 1]); continue; }
        fseek(f, 0, SEEK_END); long bytes = ftell(f); fseek(f, 0, SEEK_SET);
        song *s = mk((double)(bytes / 4) / SR); int16_t *raw = malloc(bytes);
        if (fread(raw, 1, bytes, f) != (size_t)bytes) { fclose(f); continue; }
        fclose(f);
        for (long i = 0; i < s->n; i++) { s->l[i] = raw[2 * i] / 32768.0f; s->r[i] = raw[2 * i + 1] / 32768.0f; }
        free(raw);
        int kind = !strcmp(argv[a + 2], "none") ? K_NONE : !strcmp(argv[a + 2], "proxy") ? K_PROXY : K_KICKS;
        if (kind != K_NONE) { int n; double *v = read_labels(argv[a + 3], &n); memcpy(s->kicks, v, n * sizeof *v); s->nk = n; }
        for (int path = 0; path <= 2; path += 2) { result R; run(&R, argv[a], kind, s, path, path == 2 ? chunk_st : chunk_lib); print(&R, tag); }
        free(s->l); free(s->r); free(s);
    }
    if (g_badargs) fprintf(stderr, "rumble_bench: %d native calls with fewer than 3 args were not counted\n", g_badargs);
    return 0;
}
