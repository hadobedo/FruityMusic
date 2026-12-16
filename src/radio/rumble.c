// Bass rumble. Copyright (C) 2026 hadobedo. GPL-3.0-or-later.
// The music is analysed as it is handed over (to the game's decoder ring in the car, to the speaker service on foot):
// mono, low-passed at 120 Hz (two 2nd-order Butterworth stages), in 5 ms frames: a bass envelope (instant attack,
// 100 ms release) against its own slow peak (8 s decay: quiet masters still shake), and kicks (the low-band level,
// smoothed over ~10 ms, rises 3 dB in 15 ms and 1.5x its running rise, 150 ms apart at least). Each frame is due when it is heard
// (handed over + the path's lead). A thread shakes the controller through the game's SET_CONTROL_SHAKE native
// (handler 0x702F3B0 = RVA 0x6C2F3B0, hash 0xECA72F2AB74C7793, args {control 0, duration ms, frequency 0..256};
// checked in the binary: [args+0x10] <= 0x100, control 0 -> the player's pad via 0x2318290), a little ahead of time
// (a native call runs on the next script frame): a short strong pulse on a kick, a softer held one under steady bass.
// At most one call per 60 ms; nothing while our music isn't heard or the game is paused.
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "rumble.h"
#include "game.h"

#define SHAKE_FN   0x702F3B0ull   // (game fact: SET_CONTROL_SHAKE's handler, natives table: hash 0xECA72F2AB74C7793)
#define FRAME      240            // 5 ms at 48 kHz
#define CAP        160.0f         // the strongest shake at 100 % (of 256: full is far too strong in the hand)
#define AHEAD      0.035          // a native call takes effect about a script frame later
#define NEV        4096           // 20 s of frames

static rumble_log_fn g_log;
static atomic_int g_on, g_strength = 70, g_active, g_lead[2] = { 150, 250 };
static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
static struct ev { double due; float lvl, kick; } g_ev[NEV];
static long g_wr, g_rd;   // under g_m
static atomic_long g_calls, g_kicks, g_fails, g_call_ms;

static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

void rumble_set(int on, int strength) {
    atomic_store(&g_on, on != 0);
    atomic_store(&g_strength, strength < 1 ? 1 : strength > 100 ? 100 : strength);
}
void rumble_lead(int car_ms, int foot_ms) { atomic_store(&g_lead[0], car_ms); atomic_store(&g_lead[1], foot_ms); }
void rumble_active(int on) { atomic_store(&g_active, on != 0); }
void rumble_flush(void) { pthread_mutex_lock(&g_m); g_rd = g_wr; pthread_mutex_unlock(&g_m); }

// ---- analysis ----
typedef struct { float b0, b1, b2, a1, a2, z1, z2; } biquad;
static float bq(biquad *f, float x) { float y = f->b0 * x + f->z1; f->z1 = f->b1 * x - f->a1 * y + f->z2; f->z2 = f->b2 * x - f->a2 * y; return y; }
static void lowpass(biquad *f, float fc) {   // RBJ cookbook, Q = 1/sqrt(2)
    float w = 2.0f * (float)M_PI * fc / 48000.0f, c = cosf(w), al = sinf(w) / (2.0f * 0.70710678f), a0 = 1 + al;
    f->b0 = (1 - c) / 2 / a0; f->b1 = (1 - c) / a0; f->b2 = f->b0; f->a1 = -2 * c / a0; f->a2 = (1 - al) / a0; f->z1 = f->z2 = 0;
}
static struct {
    biquad lp[2]; int init, n; double ss;
    float env, peak, es, hist[4], flux_avg; int hi; double since_kick;
} A;

static void frame_done(double due) {
    float e = (float)sqrt(A.ss / FRAME); A.ss = 0; A.n = 0;
    float r = expf(-5.0f / 100.0f);
    A.env = e > A.env ? e : A.env * r;
    A.peak = A.env > A.peak ? A.env : A.peak * expf(-5.0f / 8000.0f);
    if (A.peak < 0.01f) A.peak = 0.01f;
    A.es += (e * e - A.es) * 0.4f;                           // power smoothed over ~10 ms (a 5 ms frame is shorter than a bass cycle)
    float db = 10.0f * log10f(A.es + 1e-12f), d = db - A.hist[A.hi & 3]; if (d < 0) d = 0;   // the rise over 15 ms
    A.hist[A.hi++ & 3] = db;
    A.flux_avg += (d - A.flux_avg) / 200.0f;                 // about 1 s
    A.since_kick += 0.005;
    float kick = 0;
    if (d > 3.0f && d > 1.5f * A.flux_avg && e > 0.15f * A.peak && A.since_kick >= 0.15) {
        kick = fminf(1.0f, d / 12.0f); A.since_kick = 0; atomic_fetch_add(&g_kicks, 1);
    }
    float lvl = powf(fminf(1.0f, A.env / A.peak), 0.65f);
    long w = g_wr;
    if (w - g_rd >= NEV) g_rd = w - NEV + 1;                 // (nobody takes them: the oldest go)
    g_ev[w % NEV] = (struct ev){ due, lvl, kick };
    g_wr = w + 1;
}
void rumble_feed(int path, const int16_t *pcm, long frames) {
    if (!atomic_load(&g_on) || frames <= 0) return;
    double t0 = now_s() + atomic_load(&g_lead[path ? 1 : 0]) / 1000.0;
    pthread_mutex_lock(&g_m);
    if (!A.init) { lowpass(&A.lp[0], 120); lowpass(&A.lp[1], 120); A.peak = 0.05f; for (int k = 0; k < 4; k++) A.hist[k] = -120; A.since_kick = 1; A.init = 1; }
    for (long i = 0; i < frames; i++) {
        float x = (pcm[2 * i] + pcm[2 * i + 1]) * (0.5f / 32768.0f);
        float y = bq(&A.lp[1], bq(&A.lp[0], x));
        A.ss += (double)y * y;
        if (++A.n == FRAME) frame_done(t0 + (i + 1) / 48000.0);
    }
    pthread_mutex_unlock(&g_m);
}

// ---- the shake thread ----
static int shake(int ms, int freq) {
    uint64_t a[3] = { 0, (uint64_t)ms, (uint64_t)freq }, r[3];
    double t = now_s();
    int rc = game_native(SHAKE_FN, 3, a, r);
    atomic_store(&g_call_ms, (long)((now_s() - t) * 1000));
    if (rc) atomic_fetch_add(&g_fails, 1); else atomic_fetch_add(&g_calls, 1);
    return rc;
}
static void *thread(void *arg) {
    (void)arg;
    double last = 0, last_kick = 0, backoff = 0; int fails = 0, said = 0;
    for (;;) {
        usleep(5000);
        double now = now_s();
        float kick = 0, lvl = 0; int any = 0;
        pthread_mutex_lock(&g_m);
        while (g_rd < g_wr && g_ev[g_rd % NEV].due <= now + AHEAD) {
            struct ev *e = &g_ev[g_rd % NEV]; g_rd++;
            if (e->due < now - 0.1) continue;                    // (late: a stall; not shaken out of time)
            if (e->kick > kick) kick = e->kick;
            lvl = e->lvl; any = 1;
        }
        pthread_mutex_unlock(&g_m);
        if (!any || !atomic_load(&g_on) || !atomic_load(&g_active) || now < backoff) continue;
        float s = atomic_load(&g_strength) / 100.0f;
        int ms = 0, f = 0;
        if (kick > 0 && now - last >= 0.06) { ms = 100; f = (int)(CAP * s * (0.6f + 0.4f * kick)); last_kick = now; }
        else if (lvl > 0.3f && now - last >= 0.12 && now - last_kick >= 0.2) { ms = 140; f = (int)(CAP * s * 0.45f * lvl); }
        if (!ms || f < 20) continue;
        last = now;
        if (shake(ms, f > 256 ? 256 : f)) {
            if (++fails >= 5) { backoff = now + 5; fails = 0; if (g_log && said++ < 5) g_log("rumble: the shake call keeps failing: again in 5 s"); }
        } else fails = 0;
    }
    return NULL;
}
int rumble_start(rumble_log_fn log) {
    g_log = log;
    pthread_t t;
    if (pthread_create(&t, NULL, thread, NULL)) return -1;
    pthread_detach(t);
    return 0;
}
void rumble_stats(char *out, int n) {
    snprintf(out, n, "rumble %s, strength %d%%, lead car %d ms / foot %d ms, %ld shakes (%ld kicks seen), %ld failed, last call %ld ms%s",
             atomic_load(&g_on) ? "on" : "off", atomic_load(&g_strength), atomic_load(&g_lead[0]), atomic_load(&g_lead[1]),
             atomic_load(&g_calls), atomic_load(&g_kicks), atomic_load(&g_fails), atomic_load(&g_call_ms),
             atomic_load(&g_active) ? "" : " (not active: our music isn't heard)");
}
