// Bass rumble tests: the real detector on synthetic music, and the real feed and shake thread with a fake controller.
//   rumble_test         the tests (make check)
//   rumble_test train   fits the kick model on synthetic songs and prints it (tests/rumble_train.py writes it into
//                       src/radio/rumble.c), with a report on held-out songs
//   rumble_test eval    that report for the model built into rumble.c, next to the old detector
//   rumble_test train-real DIR        fits it on real recordings (+ the synthetic songs), DIR from
//                                     tests/rumble_train_data.py; the threshold is picked on DIR's tune split
//   rumble_test eval-real DIR [SPLIT] the built-in model on DIR's val (or another) split, next to the old detector
// The songs are synthetic (seeded, so every run is the same): kicks with a pitch drop and sometimes a click, held and
// wobbling bass lines, snares, hats, toms, pads, quiet and loud masters. Real recordings are not in here: these numbers
// say the detector does what it was built for, not how it does on every real song.
#include <assert.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "../src/radio/rumble.h"
#include "../src/radio/rumble_detect.h"
#include "../src/radio/game.h"

#define SR 48000
#define SONG (8 * SR)
#define MAXON 256

// ---- the fake controller ----
static atomic_int calls, kick_calls, bass_calls, max_kick, max_bass;
static atomic_long kick_call_ns;
static long mono_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000L + t.tv_nsec; }
int game_native(uint64_t fn, int argc, const uint64_t *args, uint64_t ret[3]) {
    (void)fn; (void)ret;
    assert(argc == 3 && args[2] >= 20 && args[2] <= 160);
    assert(args[1] == 80 || args[1] == 120);
    if (args[1] == 80) { kick_calls++; if ((int)args[2] > max_kick) max_kick = (int)args[2]; if (!kick_call_ns) kick_call_ns = mono_ns(); }
    else { bass_calls++; if ((int)args[2] > max_bass) max_bass = (int)args[2]; }
    calls++;
    return 0;
}

// ---- synthetic songs ----
typedef struct { uint64_t s; } rng;
static double U(rng *r) { r->s = r->s * 6364136223846793005ULL + 1442695040888963407ULL; return (r->s >> 11) * (1.0 / 9007199254740992.0); }
static double R(rng *r, double a, double b) { return a + (b - a) * U(r); }
static double N(rng *r) { return 2 * U(r) - 1; }
typedef struct { int n, on[MAXON]; char care[MAXON]; double amp[MAXON]; int kicks; } truth;

static void kick(float *x, int pos, double amp, double f0, double f1, double tp, double dec, double click, rng *r) {
    double ph = 0, prev = 0;
    for (int i = 0; i < (int)(dec * 6 * SR) && pos + i < SONG; i++) {
        double t = (double)i / SR, f = f1 + (f0 - f1) * exp(-t / tp), nz = N(r), hp = nz - prev; prev = nz;
        ph += 2 * M_PI * f / SR;
        x[pos + i] += amp * ((1 - exp(-t / 0.0015)) * exp(-t / dec) * sin(ph) + click * hp * exp(-t / 0.002));
    }
}
static void note(float *x, int pos, int len, double amp, double f, double h2, double h3, double att, double lfo, double depth) {
    for (int i = 0; i < len + SR / 20 && pos + i < SONG; i++) {
        double t = (double)i / SR, e = fmin(1, t / att) * (i < len ? 1 : exp(-(t - (double)len / SR) / 0.012));
        if (lfo > 0) e *= 1 - depth * 0.5 * (1 + cos(2 * M_PI * lfo * t));
        double w = 2 * M_PI * f * t;
        x[pos + i] += amp * e * (sin(w) + h2 * sin(2 * w) + h3 * sin(3 * w));
    }
}
static void noise(float *x, int pos, double amp, double dec, int hp, double body, double bf, rng *r) {
    double p1 = 0, p2 = 0;
    for (int i = 0; i < (int)(dec * 6 * SR) && pos + i < SONG; i++) {
        double t = (double)i / SR, nz = N(r), d1 = nz - p1, d2 = d1 - p2; p1 = nz; p2 = d1;
        x[pos + i] += amp * exp(-t / dec) * (hp ? d2 * 0.5 : 0.6 * nz + 0.3 * d1) + amp * body * exp(-t / 0.05) * sin(2 * M_PI * bf * t);
    }
}
static void tom(float *x, int pos, double amp, double f, double dec) {
    double ph = 0;
    for (int i = 0; i < (int)(dec * 6 * SR) && pos + i < SONG; i++) {
        double t = (double)i / SR; ph += 2 * M_PI * f * (1 + 0.15 * exp(-t / 0.03)) / SR;
        x[pos + i] += amp * (1 - exp(-t / 0.003)) * exp(-t / dec) * sin(ph);
    }
}
// style: -1 any, else 0 four on the floor, 1 breakbeat, 2 half time, 3 no kicks, 4 sparse, 5 busy drums but no kick
static void song(uint64_t seed, float *x, truth *tr, int style, double master_db) {
    rng r = { seed * 0x9E3779B97F4A7C15ULL + 12345 }; U(&r);
    memset(x, 0, SONG * sizeof *x); memset(tr, 0, sizeof *tr);
    double u = U(&r);
    if (style < 0) style = u < 0.25 ? 0 : u < 0.45 ? 1 : u < 0.57 ? 2 : u < 0.7 ? 3 : u < 0.85 ? 4 : 5;
    double bpm = R(&r, 70, 175), beat = 60 / bpm, six = beat / 4;
    double kf0 = R(&r, 110, 230), kf1 = R(&r, 38, 70), ktp = R(&r, 0.006, 0.035), kdec = R(&r, 0.05, 0.35), kclick = U(&r) < 0.4 ? 0 : R(&r, 0.05, 0.6);
    double kgain = pow(10, R(&r, -14, 0) / 20), master = pow(10, (isnan(master_db) ? R(&r, -36, -2) : master_db) / 20);
    int has_bass = U(&r) < 0.75, bass_div = 1 << (int)R(&r, 0, 3), wob = U(&r) < 0.25, has_snare = U(&r) < 0.7, has_hat = U(&r) < 0.7;
    int has_tom = U(&r) < 0.4, has_pad = U(&r) < 0.6, brk = U(&r) < 0.3;
    double bgain = pow(10, R(&r, -16, 0) / 20), bh2 = R(&r, 0, 0.5), bh3 = R(&r, 0, 0.3), batt = R(&r, 0.003, 0.04);
    double sgain = pow(10, R(&r, -14, -2) / 20), hgain = pow(10, R(&r, -24, -8) / 20), pgain = pow(10, R(&r, -24, -10) / 20);
    double lfo = R(&r, 1, 8), brk0 = R(&r, 2, 5);
    int nsix = (int)(8 / six);
    static const int breakpat[16] = { 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0 };
    for (int k = 0; k < nsix; k++) {
        int pos = (int)(k * six * SR), b = k % 16, iskick = 0;
        double t = k * six;
        if (style == 0) iskick = k % 4 == 0;
        else if (style == 1) iskick = breakpat[b] || (k % 2 == 0 && U(&r) < 0.15);
        else if (style == 2) iskick = b == 0 || b == 10;
        else if (style == 4) iskick = k % 32 == 0 || (k % 32 > 26 && U(&r) < 0.3);
        if (brk && t >= brk0 && t < brk0 + 2) iskick = 0;
        if (iskick && tr->n < MAXON) {
            double vel = R(&r, 0.6, 1), a = kgain * vel;
            kick(x, pos, a, kf0 * R(&r, 0.95, 1.05), kf1, ktp, kdec, kclick, &r);
            tr->on[tr->n] = pos; tr->amp[tr->n] = a; tr->n++;
        }
        if (has_snare && (style == 2 ? b == 8 : k % 8 == 4)) noise(x, pos, sgain * R(&r, 0.7, 1), R(&r, 0.05, 0.15), 0, R(&r, 0, 0.5), R(&r, 160, 240), &r);
        if (has_hat && k % 2 == 0) noise(x, pos, hgain * R(&r, 0.5, 1), R(&r, 0.01, 0.04), 1, 0, 0, &r);
        if (has_tom && b >= 12 && (k / 16) % 4 == 3 && U(&r) < 0.6) tom(x, pos, sgain, R(&r, 80, 160), R(&r, 0.15, 0.3));
        if (style == 5 && U(&r) < 0.12) noise(x, pos, sgain * R(&r, 0.5, 1), R(&r, 0.05, 0.15), 0, R(&r, 0, 0.5), R(&r, 160, 240), &r);
        if (style == 5 && U(&r) < 0.08) tom(x, pos, sgain * R(&r, 0.5, 1), R(&r, 80, 160), R(&r, 0.15, 0.3));
        if (has_bass && k % (2 * bass_div) == 0) {
            int len = (int)(2 * bass_div * six * SR * (U(&r) < 0.5 ? 1 : R(&r, 0.4, 0.9)));
            note(x, pos, len, bgain * R(&r, 0.7, 1), R(&r, 35, 110), bh2, bh3, batt, wob ? lfo : 0, 0.8);
        }
        if (has_pad && k % 16 == 0)
            for (int v = 0; v < 3; v++) note(x, pos, (int)(16 * six * SR), pgain / 3, R(&r, 220, 660), 0, 0, 0.15, 0, 0);
    }
    double drop0 = U(&r) < 0.25 ? R(&r, 1, 5) : 99, drop = pow(10, R(&r, -20, -6) / 20);   // a quieter part
    for (int i = 0; i < SONG; i++) { double v = x[i] * master * ((double)i / SR >= drop0 && (double)i / SR < drop0 + 3 ? drop : 1); x[i] = (float)(v > 1 ? 1 : v < -1 ? -1 : v); }
    for (int k = 0; k < tr->n; k++) {   // a kick counts if it's loud enough to shake for
        double t = (double)tr->on[k] / SR, g = master * (t >= drop0 && t < drop0 + 3 ? drop : 1);
        tr->care[k] = 20 * log10(tr->amp[k] * g) > -44; tr->kicks += tr->care[k];
    }
}

// ---- running a detector over a song ----
typedef struct { int n, at[2048]; float bass_frames, frames, kick_lvl; } dets;
static void run(const float *x, const rumble_model *m, dets *d, float (*feat)[RD_NFEAT], float *p) {
    static rumble_det det; rumble_obs o;
    rumble_det_init(&det); if (m) rumble_det_model(&det, m);
    memset(d, 0, sizeof *d);
    for (int i = 0, f = 0; i < SONG; i++) if (rumble_det_push(&det, x[i], &o)) {
        if (feat) memcpy(feat[f], o.feat, sizeof o.feat);
        if (p) p[f] = o.p;
        if (o.kick > 0 && d->n < 2048) d->at[d->n++] = i + 1;
        d->bass_frames += o.bass > 0.3f; d->frames++; f++;
    }
}
static void run_old(const float *x, dets *d) {   // the detector before this one (FruityMusic 0.3.0), for comparison
    struct { float b0, b1, b2, a1, a2, z1, z2; } lp[2];
    for (int k = 0; k < 2; k++) {
        float w = 2.0f * (float)M_PI * 120 / 48000.0f, c = cosf(w), al = sinf(w) / (2.0f * 0.70710678f), a0 = 1 + al;
        lp[k].b0 = (1 - c) / 2 / a0; lp[k].b1 = (1 - c) / a0; lp[k].b2 = lp[k].b0; lp[k].a1 = -2 * c / a0; lp[k].a2 = (1 - al) / a0; lp[k].z1 = lp[k].z2 = 0;
    }
    float env = 0, peak = 0.05f, es = 0, hist[4] = { -120, -120, -120, -120 }, flux_avg = 0; int hi = 0, n = 0; double ss = 0, since = 1;
    memset(d, 0, sizeof *d);
    for (int i = 0; i < SONG; i++) {
        float y = x[i];
        for (int k = 0; k < 2; k++) { float o = lp[k].b0 * y + lp[k].z1; lp[k].z1 = lp[k].b1 * y - lp[k].a1 * o + lp[k].z2; lp[k].z2 = lp[k].b2 * y - lp[k].a2 * o; y = o; }
        ss += (double)y * y;
        if (++n < 240) continue;
        float e = (float)sqrt(ss / 240); ss = 0; n = 0;
        env = e > env ? e : env * expf(-5.0f / 100.0f);
        peak = env > peak ? env : peak * expf(-5.0f / 8000.0f); if (peak < 0.01f) peak = 0.01f;
        es += (e * e - es) * 0.4f;
        float db = 10.0f * log10f(es + 1e-12f), dd = db - hist[hi & 3]; if (dd < 0) dd = 0; hist[hi++ & 3] = db;
        flux_avg += (dd - flux_avg) / 200.0f; since += 0.005;
        if (dd > 3.0f && dd > 1.5f * flux_avg && e > 0.15f * peak && since >= 0.15 && d->n < 2048) { d->at[d->n++] = i + 1; since = 0; }
    }
}
// event scores: a detection within 0..50 ms after a kick's start finds it (latency from the kick's start to the end
// of the frame that fired); a detection near a kick too quiet to count is neither right nor wrong
typedef struct { double tp, fp, fn, lat, lat_max, songs_nokick_fp, nokick_s; } score;
static void grade(const truth *tr, const dets *d, score *s, int nokick) {
    char used[MAXON] = { 0 };
    for (int k = 0; k < d->n; k++) {
        int best = -1;
        for (int j = 0; j < tr->n; j++) { int dt = d->at[k] - tr->on[j]; if (!used[j] && dt >= 0 && dt <= SR / 20) { best = j; break; } }
        if (best < 0) { s->fp++; if (nokick) s->songs_nokick_fp++; continue; }
        used[best] = 1;
        if (tr->care[best]) { double l = (d->at[k] - tr->on[best]) * 1000.0 / SR; s->tp++; s->lat += l; if (l > s->lat_max) s->lat_max = l; }
    }
    for (int j = 0; j < tr->n; j++) if (tr->care[j] && !used[j]) s->fn++;
    if (nokick) s->nokick_s += 8;
}
static double f1(const score *s) { return 2 * s->tp / (2 * s->tp + s->fp + s->fn + 1e-9); }
static void report(const char *name, const score *s) {
    printf("%-9s F1 %.3f  precision %.3f  recall %.3f  latency mean %.1f ms max %.1f ms  false kicks with no drums %.1f/min\n",
           name, f1(s), s->tp / (s->tp + s->fp + 1e-9), s->tp / (s->tp + s->fn + 1e-9), s->lat / (s->tp + 1e-9), s->lat_max,
           s->songs_nokick_fp * 60 / (s->nokick_s + 1e-9));
}
#define TRAIN_SEED 1000
#define TRAIN_SONGS 150
#define TEST_SEED 900000
#define TEST_SONGS 40
static void evaluate(const rumble_model *m, score *s, score *old, int seed0, int nsongs) {
    static float x[SONG]; truth tr; dets d;
    memset(s, 0, sizeof *s); if (old) memset(old, 0, sizeof *old);
    for (int k = 0; k < nsongs; k++) {
        song(seed0 + k, x, &tr, -1, NAN);
        run(x, m, &d, NULL, NULL); grade(&tr, &d, s, tr.n == 0);
        if (old) { run_old(x, &d); grade(&tr, &d, old, tr.n == 0); }
    }
}

// ---- training: the small net, class-balanced cross-entropy, Adam, seeded ----
static int train(void) {
    enum { F = RD_NFEAT, HN = RD_HID, FR = SONG / RD_HOP, EPOCHS = 60, BATCH = 256 };
    static float x[SONG], feat[FR][RD_NFEAT];
    long cap = (long)TRAIN_SONGS * FR, m = 0, npos = 0;
    float *X = malloc(cap * F * sizeof *X); signed char *Y = malloc(cap); long *ord = malloc(cap * sizeof *ord);
    truth tr; dets d;
    for (int s = 0; s < TRAIN_SONGS; s++) {
        song(TRAIN_SEED + s, x, &tr, -1, NAN);
        run(x, NULL, &d, feat, NULL);
        for (int f = 0; f < FR; f++) {
            int te = (f + 1) * RD_HOP, lab = 0;
            for (int j = 0; j < tr.n; j++) {
                int dt = te - tr.on[j];
                if (tr.care[j] && dt >= 600 && dt <= 1440) { lab = 1; break; }   // 12.5..30 ms after a kick starts
                if (dt > 0 && dt < 600) { lab = -1; break; }   // (earlier: not taught either way)
                if (dt > 0 && dt <= 3840) lab = -1;      // (the kick's own tail, or one too quiet: not taught either way)
            }
            if (lab < 0) continue;
            memcpy(X + m * F, feat[f], sizeof feat[f]); Y[m] = (signed char)lab; npos += lab; m++;
        }
    }
    double mu[F] = { 0 }, sd[F] = { 0 };
    for (long i = 0; i < m; i++) for (int k = 0; k < F; k++) mu[k] += X[i * F + k] / (double)m;
    for (long i = 0; i < m; i++) for (int k = 0; k < F; k++) sd[k] += pow(X[i * F + k] - mu[k], 2) / m;
    for (int k = 0; k < F; k++) { sd[k] = sqrt(sd[k]) + 1e-3; for (long i = 0; i < m; i++) X[i * F + k] = (float)((X[i * F + k] - mu[k]) / sd[k]); }
    // parameters, gradients, Adam moments: one flat vector
    enum { NP = HN * F + HN + HN + 1 };
    static double P[NP], G[NP], M1[NP], M2[NP];
    double *W1 = P, *B1 = P + HN * F, *W2 = B1 + HN, *B2 = W2 + HN;
    rng r = { 42 };
    for (int k = 0; k < HN * F; k++) W1[k] = N(&r) * sqrt(6.0 / (F + HN));
    for (int h = 0; h < HN; h++) W2[h] = N(&r) * sqrt(6.0 / (HN + 1));
    double wpos = sqrt((double)(m - npos) / npos), lr = 0.003, b1t = 1, b2t = 1;
    for (long i = 0; i < m; i++) ord[i] = i;
    for (int ep = 0; ep < EPOCHS; ep++) {
        for (long i = m - 1; i > 0; i--) { long j = (long)(U(&r) * (i + 1)); long t = ord[i]; ord[i] = ord[j]; ord[j] = t; }
        double loss = 0;
        for (long s0 = 0; s0 < m; s0 += BATCH) {
            memset(G, 0, sizeof G);
            long s1 = s0 + BATCH < m ? s0 + BATCH : m;
            for (long q = s0; q < s1; q++) {
                const float *xi = X + ord[q] * F; double hid[HN], z = *B2;
                for (int h = 0; h < HN; h++) { double a = B1[h]; for (int k = 0; k < F; k++) a += W1[h * F + k] * xi[k]; hid[h] = tanh(a); z += W2[h] * hid[h]; }
                double p = 1 / (1 + exp(-z)), y = Y[ord[q]], sw = y > 0 ? wpos : 1, dz = sw * (p - y);
                loss += -sw * (y > 0 ? log(p + 1e-12) : log(1 - p + 1e-12));
                G[NP - 1] += dz;
                for (int h = 0; h < HN; h++) {
                    double dh = dz * W2[h] * (1 - hid[h] * hid[h]);
                    G[HN * F + HN + h] += dz * hid[h]; G[HN * F + h] += dh;
                    for (int k = 0; k < F; k++) G[h * F + k] += dh * xi[k];
                }
            }
            b1t *= 0.9; b2t *= 0.999;
            for (int k = 0; k < NP; k++) {
                double g = G[k] / (s1 - s0) + (k < HN * F ? 1e-4 * P[k] : 0);
                M1[k] = 0.9 * M1[k] + 0.1 * g; M2[k] = 0.999 * M2[k] + 0.001 * g * g;
                P[k] -= lr * (M1[k] / (1 - b1t)) / (sqrt(M2[k] / (1 - b2t)) + 1e-8);
            }
        }
        if (ep == EPOCHS - 1 || ep % 10 == 0) fprintf(stderr, "epoch %d: loss %.4f\n", ep, loss / m);
        if (ep == EPOCHS * 3 / 4) lr *= 0.3;
    }
    rumble_model mo; memset(&mo, 0, sizeof mo);   // standardising folded in
    for (int h = 0; h < HN; h++) {
        double b = B1[h];
        for (int k = 0; k < F; k++) { mo.w1[h][k] = (float)(W1[h * F + k] / sd[k]); b -= W1[h * F + k] * mu[k] / sd[k]; }
        mo.b1[h] = (float)b; mo.w2[h] = (float)W2[h];
    }
    mo.b2 = (float)*B2;
    double best = -1; float best_th = 0.5f; score s;   // the threshold: the best event F1 on the training songs
    static const float ths[] = { 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.85f, 0.9f, 0.93f, 0.95f, 0.97f, 0.98f, 0.99f };
    for (int t = 0; t < (int)(sizeof ths / sizeof *ths); t++) {
        mo.thresh = ths[t];
        evaluate(&mo, &s, NULL, TRAIN_SEED, 60);
        if (f1(&s) > best + 1e-9) { best = f1(&s); best_th = mo.thresh; }
    }
    mo.thresh = best_th;
    printf("// %ld training frames (%ld of them a kick's start), %d songs from seed %d\n", m, npos, TRAIN_SONGS, TRAIN_SEED);
    printf("// BEGIN MODEL\nstatic const rumble_model MODEL = {\n    .w1 = {\n");
    for (int h = 0; h < HN; h++) { printf("        {"); for (int k = 0; k < F; k++) printf("%s%.6ff", k ? ", " : " ", mo.w1[h][k]); printf(" },\n"); }
    printf("    },\n    .b1 = {"); for (int h = 0; h < HN; h++) printf("%s%.6ff", h ? ", " : " ", mo.b1[h]);
    printf(" },\n    .w2 = {"); for (int h = 0; h < HN; h++) printf("%s%.6ff", h ? ", " : " ", mo.w2[h]);
    printf(" },\n    .b2 = %.6ff, .thresh = %.2ff,\n};\n// END MODEL\n", mo.b2, mo.thresh);
    score old; evaluate(&mo, &s, &old, TEST_SEED, TEST_SONGS);
    printf("held-out songs (%d, seed %d):\n", TEST_SONGS, TEST_SEED); report("new", &s); report("old", &old);
    free(X); free(Y); free(ord);
    return 0;
}

// ---- training on real recordings (tests/rumble_train_data.py builds DIR; see tests/rumble_train.md) ----
// DIR/manifest.tsv: clip split kind drums_group backing_group seconds kicks care; DIR/labels.tsv: clip sample care;
// DIR/clips/<clip>.s16: 48 kHz mono int16. Splits: train (fit), tune (threshold), val (reported once, never tuned on).
typedef struct { char name[16], split[8], kind[12], bg[96]; long n0, nk; } rclip;
static rclip *RC; static int NRC; static long *RK; static char *RKC;   // kicks: sample, care (by clip, in order)
static const char *RDIR;

static void real_load(const char *dir) {
    char p[4096], line[1024]; RDIR = dir;
    snprintf(p, sizeof p, "%s/manifest.tsv", dir);
    FILE *f = fopen(p, "r"); if (!f) { perror(p); exit(1); }
    int cap = 0; NRC = 0;
    if (!fgets(line, sizeof line, f)) exit(1);
    while (fgets(line, sizeof line, f)) {
        if (NRC == cap) { cap = cap ? cap * 2 : 1024; RC = realloc(RC, cap * sizeof *RC); }
        rclip *c = &RC[NRC]; memset(c, 0, sizeof *c);
        char dg[256];
        if (sscanf(line, "%15s\t%7s\t%11s\t%255s\t%95s", c->name, c->split, c->kind, dg, c->bg) != 5) continue;
        NRC++;
    }
    fclose(f);
    snprintf(p, sizeof p, "%s/labels.tsv", dir);
    f = fopen(p, "r"); if (!f) { perror(p); exit(1); }
    long kc = 0, kn = 0; int ci = 0; char nm[16]; long s; int care;
    for (int i = 0; i < NRC; i++) RC[i].n0 = -1;
    while (fscanf(f, "%15s %ld %d", nm, &s, &care) == 3) {
        if (kn == kc) { kc = kc ? kc * 2 : 65536; RK = realloc(RK, kc * sizeof *RK); RKC = realloc(RKC, kc); }
        while (ci < NRC && strcmp(RC[ci].name, nm)) ci++;
        if (ci == NRC) { fprintf(stderr, "labels.tsv out of order at %s\n", nm); exit(1); }
        if (RC[ci].n0 < 0) RC[ci].n0 = kn;
        RC[ci].nk++; RK[kn] = s; RKC[kn] = (char)care; kn++;
    }
    fclose(f);
    fprintf(stderr, "real: %d clips, %ld labelled kicks\n", NRC, kn);
}
static float *real_audio(const rclip *c, long *n) {
    char p[4096]; snprintf(p, sizeof p, "%s/clips/%s.s16", RDIR, c->name);
    FILE *f = fopen(p, "rb"); if (!f) { perror(p); exit(1); }
    fseek(f, 0, SEEK_END); *n = ftell(f) / 2; fseek(f, 0, SEEK_SET);
    int16_t *b = malloc(*n * 2); float *x = malloc(*n * sizeof *x);
    if (fread(b, 2, *n, f) != (size_t)*n) exit(1);
    fclose(f);
    for (long i = 0; i < *n; i++) x[i] = b[i] / 32768.0f;
    free(b); return x;
}
// real-clip scores: a kick pulse from 10 ms before to 50 ms after a kick's start (label jitter) finds it
typedef struct { double tp, fp, fn, fp_drums, fp_nodrums, drums_s, nodrums_s, n; double lat[65536], when[65536]; } rscore;
static void rgrade(const rclip *c, const long *at, const float *ago, int nd, long n, rscore *s) {
    const long *on = c->n0 >= 0 ? RK + c->n0 : NULL; const char *care = c->n0 >= 0 ? RKC + c->n0 : NULL;
    char *used = calloc(c->nk + 1, 1);
    for (int k = 0; k < nd; k++) {
        long best = -1;
        for (long j = 0; j < c->nk; j++) { long dt = at[k] - on[j]; if (!used[j] && dt >= -SR / 100 && dt <= SR / 20) { best = j; break; } }
        if (best < 0) { s->fp++; if (!strcmp(c->kind, "nodrums")) s->fp_nodrums++; else s->fp_drums++; continue; }
        used[best] = 1;
        if (care[best]) {
            if (s->n < 65536) { s->lat[(long)s->n] = (at[k] - on[best]) * 1000.0 / SR; s->when[(long)s->n] = s->lat[(long)s->n] - ago[k] * 1000; s->n++; }
            s->tp++;
        }
    }
    for (long j = 0; j < c->nk; j++) if (care[j] && !used[j]) s->fn++;
    if (!strcmp(c->kind, "nodrums")) s->nodrums_s += n / (double)SR; else s->drums_s += n / (double)SR;
    free(used);
}
static int dcmp(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }
static double pct(double *v, long n, double q) { if (!n) return NAN; qsort(v, n, sizeof *v, dcmp); return v[(long)(q * (n - 1) + 0.5)]; }
static double rf1(const rscore *s) { return 2 * s->tp / (2 * s->tp + s->fp + s->fn + 1e-9); }
// runs a detector (model m; NULL: the one in rumble.c; old: the 0.3.0 one) over every clip of a split
static rumble_det RDET;
static void real_eval(const char *split, const rumble_model *m, int old, const char *bg_filter, rscore *s) {
    memset(s, 0, sizeof *s);
    static long at[65536]; static float ago[65536];
    for (int i = 0; i < NRC; i++) {
        const rclip *c = &RC[i];
        if (strcmp(c->split, split) || (bg_filter && !strstr(c->bg, bg_filter))) continue;
        long n; float *x = real_audio(c, &n); int nd = 0;
        if (old) {   // (run_old works on SONG-long buffers: in pieces)
            for (long o = 0; o < n; o += SONG) {
                static float buf[SONG]; long len = n - o < SONG ? n - o : SONG; dets d;
                memset(buf, 0, sizeof buf); memcpy(buf, x + o, len * sizeof *x); run_old(buf, &d);
                for (int k = 0; k < d.n && nd < 65536; k++) if (d.at[k] <= len) { at[nd] = o + d.at[k]; ago[nd++] = 0; }
            }
        } else {
            rumble_obs o; rumble_det_init(&RDET); if (m) rumble_det_model(&RDET, m);
            for (long j = 0; j < n; j++) if (rumble_det_push(&RDET, x[j], &o) && o.kick > 0 && nd < 65536) { at[nd] = j + 1; ago[nd++] = o.ago; }
        }
        rgrade(c, at, ago, nd, n, s);
        free(x);
    }
}
static void rreport(const char *name, rscore *s) {
    long n = (long)s->n; double *tmp = malloc((n + 1) * sizeof *tmp);
    memcpy(tmp, s->lat, n * sizeof *tmp); double lmed = pct(tmp, n, 0.5), l90 = pct(tmp, n, 0.9), lmax = n ? tmp[n - 1] : NAN;
    memcpy(tmp, s->when, n * sizeof *tmp); double wmed = pct(tmp, n, 0.5), w10 = pct(tmp, n, 0.1), w90 = pct(tmp, n, 0.9);
    free(tmp);
    printf("%-10s F1 %.3f  precision %.3f  recall %.3f  detect after onset med %.1f p90 %.1f max %.1f ms  back-dated med %.1f (p10 %.1f, p90 %.1f) ms  false kicks/min: with drums %.1f, no drums %.1f\n",
           name, rf1(s), s->tp / (s->tp + s->fp + 1e-9), s->tp / (s->tp + s->fn + 1e-9), lmed, l90, lmax, wmed, w10, w90,
           s->fp_drums * 60 / (s->drums_s + 1e-9), s->fp_nodrums * 60 / (s->nodrums_s + 1e-9));
}

static int train_real(const char *dir) {
    enum { F = RD_NFEAT, HN = RD_HID, EPOCHS = 40, BATCH = 512 };
    real_load(dir);
    long cap = 1 << 20, m = 0, npos = 0, nsyn = 0;
    float *X = malloc(cap * F * sizeof *X); signed char *Y = malloc(cap); float *Wt = malloc(cap * sizeof *Wt);
    float (*feat)[RD_NFEAT] = NULL; long featcap = 0;
    rng r = { 4242 };
    #define ADD(fv, lab, w) do { if (m == cap) { cap *= 2; X = realloc(X, cap * F * sizeof *X); Y = realloc(Y, cap); Wt = realloc(Wt, cap * sizeof *Wt); } \
        memcpy(X + m * F, fv, F * sizeof(float)); Y[m] = (signed char)(lab); Wt[m] = (w); npos += (lab); m++; } while (0)
    // frames: 12.5..30 ms after a kick (loud enough) starts: a kick; before that or in its tail (80 ms): not taught;
    // otherwise not a kick. Far-from-kick frames of real clips: half are kept (weight 2), so there's room for more songs.
    // the synthetic songs: how many and how much each frame counts (RUMBLE_SYN_SONGS, RUMBLE_SYN_WEIGHT)
    int syn_songs = getenv("RUMBLE_SYN_SONGS") ? atoi(getenv("RUMBLE_SYN_SONGS")) : 400;
    float syn_w = getenv("RUMBLE_SYN_WEIGHT") ? (float)atof(getenv("RUMBLE_SYN_WEIGHT")) : 4.0f;
    for (int pass = 0; pass < 2; pass++) for (int i = 0; i < (pass ? syn_songs : NRC); i++) {
        long n; float *x; const long *on; const char *care; long nk; static truth tr;
        if (!pass) {
            if (strcmp(RC[i].split, "train")) continue;
            x = real_audio(&RC[i], &n); on = RC[i].n0 >= 0 ? RK + RC[i].n0 : NULL; care = on ? RKC + RC[i].n0 : NULL; nk = RC[i].nk;
        } else {   // the synthetic songs too (the same ones `train` uses): drum machines and 808s are rare in E-GMD
            static float sx[SONG]; static long son[MAXON]; static char scare[MAXON];
            song(TRAIN_SEED + i, sx, &tr, -1, NAN); x = sx; n = SONG; nk = tr.n;
            for (int k = 0; k < tr.n; k++) { son[k] = tr.on[k]; scare[k] = tr.care[k]; }
            on = son; care = scare;
        }
        long fr = n / RD_HOP;
        if (fr > featcap) { featcap = fr; feat = realloc(feat, featcap * sizeof *feat); }
        rumble_obs o; rumble_det_init(&RDET);
        for (long j = 0, f = 0; j < n; j++) if (rumble_det_push(&RDET, x[j], &o)) memcpy(feat[f++], o.feat, sizeof o.feat);
        long j0 = 0;
        for (long f = 0; f < fr; f++) {
            long te = (f + 1) * RD_HOP; int lab = 0;
            while (j0 < nk && on[j0] + 3840 < te) j0++;
            for (long j = j0; j < nk && on[j] < te; j++) {
                long dt = te - on[j];
                if (care[j] && dt >= 600 && dt <= 1440) { lab = 1; break; }
                if (dt > 0 && dt <= 3840) lab = -1;
            }
            if (lab < 0) continue;
            if (pass) { ADD(feat[f], lab, syn_w); nsyn++; }
            else if (lab || U(&r) < 0.5) ADD(feat[f], lab, lab ? 1.0f : 2.0f);
        }
        if (!pass) free(x);
        if (!pass && i % 200 == 0) fprintf(stderr, "features: clip %d/%d, %ld frames\n", i, NRC, m);
    }
    fprintf(stderr, "%ld training frames (%ld kicks, %ld synthetic)\n", m, npos, nsyn);
    double mu[F] = { 0 }, sd[F] = { 0 };
    for (long i = 0; i < m; i++) for (int k = 0; k < F; k++) mu[k] += X[i * F + k] / (double)m;
    for (long i = 0; i < m; i++) for (int k = 0; k < F; k++) sd[k] += pow(X[i * F + k] - mu[k], 2) / m;
    for (int k = 0; k < F; k++) { sd[k] = sqrt(sd[k]) + 1e-3; for (long i = 0; i < m; i++) X[i * F + k] = (float)((X[i * F + k] - mu[k]) / sd[k]); }
    enum { NP = HN * F + HN + HN + 1 };
    static double P[NP], G[NP], M1[NP], M2[NP];
    double *W1 = P, *B1 = P + HN * F, *W2 = B1 + HN, *B2 = W2 + HN;
    for (int k = 0; k < HN * F; k++) W1[k] = N(&r) * sqrt(6.0 / (F + HN));
    for (int h = 0; h < HN; h++) W2[h] = N(&r) * sqrt(6.0 / (HN + 1));
    double wneg = 0; for (long i = 0; i < m; i++) if (!Y[i]) wneg += Wt[i];
    double wpos = sqrt(wneg / npos), lr = 0.003, b1t = 1, b2t = 1;
    long *ord = malloc(m * sizeof *ord); for (long i = 0; i < m; i++) ord[i] = i;
    for (int ep = 0; ep < EPOCHS; ep++) {
        for (long i = m - 1; i > 0; i--) { long j = (long)(U(&r) * (i + 1)); long t = ord[i]; ord[i] = ord[j]; ord[j] = t; }
        double loss = 0, wsum = 0;
        for (long s0 = 0; s0 < m; s0 += BATCH) {
            memset(G, 0, sizeof G);
            long s1 = s0 + BATCH < m ? s0 + BATCH : m; double bw = 0;
            for (long q = s0; q < s1; q++) {
                const float *xi = X + ord[q] * F; double hid[HN], z = *B2;
                for (int h = 0; h < HN; h++) { double a = B1[h]; for (int k = 0; k < F; k++) a += W1[h * F + k] * xi[k]; hid[h] = tanh(a); z += W2[h] * hid[h]; }
                double p = 1 / (1 + exp(-z)), y = Y[ord[q]], sw = (y > 0 ? wpos : 1) * Wt[ord[q]], dz = sw * (p - y);
                loss += -sw * (y > 0 ? log(p + 1e-12) : log(1 - p + 1e-12)); bw += sw;
                G[NP - 1] += dz;
                for (int h = 0; h < HN; h++) {
                    double dh = dz * W2[h] * (1 - hid[h] * hid[h]);
                    G[HN * F + HN + h] += dz * hid[h]; G[HN * F + h] += dh;
                    for (int k = 0; k < F; k++) G[h * F + k] += dh * xi[k];
                }
            }
            wsum += bw; b1t *= 0.9; b2t *= 0.999;
            for (int k = 0; k < NP; k++) {
                double g = G[k] / bw * 1.0 + (k < HN * F ? 1e-4 * P[k] : 0);
                M1[k] = 0.9 * M1[k] + 0.1 * g; M2[k] = 0.999 * M2[k] + 0.001 * g * g;
                P[k] -= lr * (M1[k] / (1 - b1t)) / (sqrt(M2[k] / (1 - b2t)) + 1e-8);
            }
        }
        fprintf(stderr, "epoch %d: loss %.4f\n", ep, loss / wsum);
        if (ep == EPOCHS * 3 / 4) lr *= 0.3;
    }
    static rumble_model mo; memset(&mo, 0, sizeof mo);
    for (int h = 0; h < HN; h++) {
        double b = B1[h];
        for (int k = 0; k < F; k++) { mo.w1[h][k] = (float)(W1[h * F + k] / sd[k]); b -= W1[h * F + k] * mu[k] / sd[k]; }
        mo.b1[h] = (float)b; mo.w2[h] = (float)W2[h];
    }
    mo.b2 = (float)*B2;
    // the threshold: the best F1 on the tune split (its own drummer and backing, never the val split), with the
    // synthetic training songs counted in too so drum machines don't fall away
    static const float ths[] = { 0.5f, 0.6f, 0.7f, 0.8f, 0.85f, 0.9f, 0.93f, 0.95f, 0.97f, 0.98f, 0.99f };
    double best = -1; float best_th = 0.9f; static rscore rs;
    for (int t = 0; t < (int)(sizeof ths / sizeof *ths); t++) {
        mo.thresh = ths[t]; score ss;
        real_eval("tune", &mo, 0, NULL, &rs); evaluate(&mo, &ss, NULL, TRAIN_SEED, 60);
        double obj = 0.75 * rf1(&rs) + 0.25 * f1(&ss);
        fprintf(stderr, "threshold %.2f: tune F1 %.3f (false/min no drums %.1f), synthetic F1 %.3f\n", ths[t], rf1(&rs),
                rs.fp_nodrums * 60 / (rs.nodrums_s + 1e-9), f1(&ss));
        if (obj > best + 1e-9) { best = obj; best_th = ths[t]; }
    }
    mo.thresh = best_th;
    printf("// trained on real recordings + %d synthetic songs (weight %.1f): %ld frames (%ld a kick's start, %ld synthetic); see tests/rumble_train.md\n",
           syn_songs, syn_w, m, npos, nsyn);
    printf("// BEGIN MODEL\nstatic const rumble_model MODEL = {\n    .w1 = {\n");
    for (int h = 0; h < HN; h++) { printf("        {"); for (int k = 0; k < F; k++) printf("%s%.6ff", k ? ", " : " ", mo.w1[h][k]); printf(" },\n"); }
    printf("    },\n    .b1 = {"); for (int h = 0; h < HN; h++) printf("%s%.6ff", h ? ", " : " ", mo.b1[h]);
    printf(" },\n    .w2 = {"); for (int h = 0; h < HN; h++) printf("%s%.6ff", h ? ", " : " ", mo.w2[h]);
    printf(" },\n    .b2 = %.6ff, .thresh = %.2ff,\n};\n// END MODEL\n", mo.b2, mo.thresh);
    free(X); free(Y); free(Wt); free(ord); free(feat);
    return 0;
}
// the report: real-data model (from rumble.c as built, or the synthetic one when that's what's built), on a split
static int eval_real(const char *dir, const char *split) {
    real_load(dir);
    static rscore s;
    printf("%s split:\n", split);
    real_eval(split, NULL, 0, NULL, &s); rreport("built-in", &s);
    real_eval(split, NULL, 1, NULL, &s); rreport("old 0.3.0", &s);
    static const char *bgs[] = { "none", "nsynth", "guitarset", "vocalset", "chopin", "brahms" };
    printf("built-in, by backing (with drums and without):\n");
    for (int b = 0; b < 6; b++) { real_eval(split, NULL, 0, bgs[b], &s); if (s.drums_s + s.nodrums_s > 0) rreport(bgs[b], &s); }
    score ss, so; evaluate(NULL, &ss, &so, TEST_SEED, TEST_SONGS);
    printf("synthetic held-out songs (%d, seed %d):\n", TEST_SONGS, TEST_SEED); report("built-in", &ss); report("old", &so);
    return 0;
}

// ---- the live feed and shake thread ----
static int tone(int path, int hz) {
    int16_t pcm[960];
    int before = calls;
    for (int i = 0; i < 40; i++) {
        for (int j = 0; j < 480; j++)
            pcm[2*j] = pcm[2*j+1] = 12000 * sin(2 * M_PI * hz * (480*i+j) / 48000.);
        rumble_feed(path, pcm, 480);
        usleep(10000);
    }
    usleep(50000);
    return calls - before;
}
static atomic_int obs_frames, obs_kicks;
static void observe(void *ctx, const rumble_obs *o, double due) { (void)ctx; (void)due; obs_frames++; obs_kicks += o->kick > 0; }
// plays mono x (n samples) in 5 ms chunks in real time; *kicks, *bass: shakes of each kind, *maxk, *maxb: the strongest
static void play(int path, const float *x, int n, int *kicks, int *bass, int *maxk, int *maxb) {
    int16_t pcm[480];
    kick_calls = bass_calls = max_kick = max_bass = 0;
    long t0 = mono_ns();
    for (int c = 0; c + 240 <= n; c += 240) {
        for (int j = 0; j < 240; j++) { double v = x[c + j] * 32767; pcm[2*j] = pcm[2*j+1] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }
        rumble_feed(path, pcm, 240);
        long next = t0 + (long)(c + 240) * 1000000000L / SR, now = mono_ns();
        if (next > now) usleep((next - now) / 1000);
    }
    usleep(150000);
    *kicks = kick_calls; *bass = bass_calls; *maxk = max_kick; *maxb = max_bass;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc > 1 && !strcmp(argv[1], "train")) return train();
    if (argc > 2 && !strcmp(argv[1], "train-real")) return train_real(argv[2]);
    if (argc > 2 && !strcmp(argv[1], "eval-real")) return eval_real(argv[2], argc > 3 ? argv[3] : "val");
    if (argc > 1 && !strcmp(argv[1], "eval")) {
        score s, old; evaluate(NULL, &s, &old, TEST_SEED, TEST_SONGS);
        printf("held-out songs (%d, seed %d):\n", TEST_SONGS, TEST_SEED); report("new", &s); report("old", &old);
        return 0;
    }
    static float x[SONG]; truth tr; dets d;

    // the detector, on held-out songs: better than the old one, early, few kicks where there are none
    score s, old; evaluate(NULL, &s, &old, TEST_SEED, TEST_SONGS);
    report("new", &s); report("old", &old);
    assert(f1(&s) >= 0.72 && f1(&s) > f1(&old) + 0.2);
    assert(s.lat / s.tp <= 22 && s.lat_max <= 50);
    assert(s.songs_nokick_fp * 60 / s.nokick_s <= 30);

    // the same song loud and quiet: about the same kicks (adaptive); far too quiet: nothing
    { int n[3]; double lv[3] = { -4, -30, -66 };
      for (int k = 0; k < 3; k++) { song(4242, x, &tr, 0, lv[k]); run(x, NULL, &d, NULL, NULL); n[k] = d.n; if (k == 2) assert(d.bass_frames == 0); }
      printf("four on the floor, %d kicks: %d detected at -4 dB, %d at -30 dB, %d at -66 dB\n", tr.n, n[0], n[1], n[2]);
      assert(abs(n[0] - tr.n) <= tr.n / 10 && abs(n[1] - n[0]) <= tr.n / 10 && n[2] == 0); }

    // a held bass note: sustained bass, no kicks after its start; a wobbling one: hardly any kicks
    { memset(x, 0, sizeof x); note(x, SR / 10, 4 * SR, 0.3, 55, 0.3, 0.1, 0.01, 0, 0);
      run(x, NULL, &d, NULL, NULL);
      assert(d.n <= 1 && d.bass_frames > 0.4 * d.frames);
      double held = 100 * d.bass_frames / d.frames;
      memset(x, 0, sizeof x); note(x, 0, 8 * SR - SR / 10, 0.3, 45, 0.3, 0, 0.01, 4, 0.8);
      run(x, NULL, &d, NULL, NULL);
      printf("held bass: bass %.0f%% of frames; wobbling bass (4 Hz): %d kicks in 8 s\n", held, d.n);
      assert(d.n <= 4); }

    // the feed: routing by source, opt-in, the old tone checks
    assert(!rumble_start(NULL));
    rumble_observe(observe, NULL);
    rumble_active(RUMBLE_STATION);
    assert(!tone(2, 60));
    rumble_set(1, 20);
    assert(rumble_station());
    assert(!tone(0, 60) && !tone(1, 60));
    assert(!tone(2, 0) && !tone(2, 2000));
    assert(tone(2, 60));
    rumble_active(RUMBLE_OFF);
    assert(!tone(2, 60));
    rumble_active(RUMBLE_LIBRARY);
    assert(!rumble_station() && !tone(2, 60));
    rumble_lead(0, 0);
    assert(tone(0, 60) && tone(1, 60));
    rumble_lead(800, 800);
    assert(!tone(0, 60));
    rumble_active(RUMBLE_STATION);
    assert(!tone(2, 0) && !tone(2, 0));
    assert(obs_frames > 0);

    // a game station (already heard): kicks are short strong pulses, held bass a weaker longer buzz, and the first
    // kick shakes soon after its audio arrives (no lookahead)
    { int k, b, mk, mb;
      rumble_set(1, 100);
      memset(x, 0, sizeof x);
      for (int i = 0; i < 6; i++) kick(x, SR / 5 + i * SR / 2, 0.8, 180, 50, 0.02, 0.15, 0.3, &(rng){ 7 });
      kick_call_ns = 0; long t0 = mono_ns();
      play(2, x, 3 * SR + SR / 2, &k, &b, &mk, &mb);
      double lat = (kick_call_ns - t0) / 1e6 - 200;   // the first kick starts 200 ms in
      printf("kicks alone: %d kick pulses (strongest %d), %d bass calls, first pulse %.1f ms after its audio\n", k, mk, b, lat);
      assert(k >= 5 && k <= 7 && mk >= 0.55 * 160 && b <= 2 && lat >= 0 && lat <= 30);
      memset(x, 0, sizeof x); note(x, SR / 10, 3 * SR, 0.4, 50, 0.2, 0, 0.02, 0, 0);
      play(2, x, 3 * SR + SR / 2, &k, &b, &mk, &mb);
      printf("held bass alone: %d kick pulses, %d bass calls (strongest %d)\n", k, b, mb);
      assert(k <= 1 && b >= 15 && mb <= 0.5 * 160 + 1 && mb >= 20);
      song(31337, x, &tr, 0, -60);
      play(2, x, 3 * SR, &k, &b, &mk, &mb);
      assert(!k && !b);
      int seen = obs_kicks; rumble_observe(NULL, NULL); assert(seen > 0); }

    rumble_set(0, 20);
    assert(!tone(2, 60));
    char st[256]; rumble_stats(st, sizeof st); puts(st);
    puts("rumble: passed");
}
