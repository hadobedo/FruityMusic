// DualSense haptics waveform (see hwave.h). Copyright (C) 2026 hadobedo. GPL-3.0-or-later.
#include <math.h>
#include <string.h>
#include "hwave.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define KICK_LEN   7200      // 150 ms thump
#define KICK_F0    110.0f    // its pitch falls from about here...
#define KICK_F1    48.0f     // ...to here
#define KICK_FALL  0.025f    // (s)
#define KICK_DEC   0.045f    // amplitude decay (s)
#define KICK_ATT   0.001f    // attack (s): no click
#define DUCK       0.6f      // the bass under a thump: down to 40 %
#define ENV_ATT    (1.0f - expf(-1.0f / (0.010f * HWAVE_RATE)))   // the bass gate: 10 ms up
#define ENV_REL    (1.0f - expf(-1.0f / (0.080f * HWAVE_RATE)))   // 80 ms down
#define PEAK_DEC   expf(-1.0f / (4.0f * HWAVE_RATE))              // levelling: the bass's peak, 4 s decay
#define PEAK_FLOOR 0.003f    // (about -50 dB: quieter bass isn't brought up past this)
#define DC_R       0.9987f   // DC blocker, ~10 Hz
#define TINY       1e-20f    // under this a filter's state is silence (and no denormals)

static float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }   // NaN -> lo
static float clamp_or(float x, float lo, float hi, float def) { return x == x ? clampf(x, lo, hi) : def; }

static void lowpass(hwave_bq *f, float fc) {    // RBJ, Q = 1/sqrt(2)
    float w = 2.0f * (float)M_PI * fc / HWAVE_RATE, c = cosf(w), al = sinf(w) / (2.0f * 0.70710678f), a0 = 1 + al;
    f->b0 = (1 - c) / 2 / a0; f->b1 = (1 - c) / a0; f->b2 = f->b0; f->a1 = -2 * c / a0; f->a2 = (1 - al) / a0; f->z1 = f->z2 = 0;
}
static void highpass(hwave_bq *f, float fc) {   // RBJ, Q = 1/sqrt(2)
    float w = 2.0f * (float)M_PI * fc / HWAVE_RATE, c = cosf(w), al = sinf(w) / (2.0f * 0.70710678f), a0 = 1 + al;
    f->b0 = (1 + c) / 2 / a0; f->b1 = -(1 + c) / a0; f->b2 = f->b0; f->a1 = -2 * c / a0; f->a2 = (1 - al) / a0; f->z1 = f->z2 = 0;
}
static inline float bq(hwave_bq *f, float x) {
    float y = f->b0 * x + f->z1;
    f->z1 = f->b1 * x - f->a1 * y + f->z2; f->z2 = f->b2 * x - f->a2 * y;
    return y;
}
static void bq_flush(hwave_bq *f) { if (fabsf(f->z1) < TINY && fabsf(f->z2) < TINY) f->z1 = f->z2 = 0; }

hwave_cfg hwave_defaults(void) { return (hwave_cfg){ .enabled = 0, .gain = 0.7f, .cap = 0.3f, .bass = 0.6f, .kick = 1.0f }; }

static hwave_cfg sane(const hwave_cfg *c) {
    hwave_cfg d = hwave_defaults(), o;
    o.enabled = c->enabled != 0;
    o.gain = clamp_or(c->gain, 0, 1, d.gain);
    o.cap  = clamp_or(c->cap, 0, HWAVE_CAP_MAX, d.cap);
    o.bass = clamp_or(c->bass, 0, 1, d.bass);
    o.kick = clamp_or(c->kick, 0, 1, d.kick);
    return o;
}

void hwave_reset(hwave *h) {
    rumble_det_init(&h->det);
    for (int k = 0; k < 2; k++) { highpass(&h->hp[k], 25); lowpass(&h->lp[k], 120); }
    memset(h->line, 0, sizeof h->line); h->li = 0;
    h->peak = PEAK_FLOOR; h->env = h->env_to = 0;
    for (int k = 0; k < HWAVE_VOICES; k++) h->v[k] = (hwave_voice){ .wait = 0, .t = -1 };
    h->vn = 0; h->duck = 0; h->dc_x = h->dc_y = 0; h->kicks = 0;
}

void hwave_init(hwave *h, const hwave_cfg *cfg) {
    hwave_cfg d = hwave_defaults();
    memset(h, 0, sizeof *h);
    h->cfg = sane(cfg ? cfg : &d);
    hwave_reset(h);
    h->fade = 0; h->fade_dir = h->cfg.enabled ? 1 : 0;   // (enabled at init: fade in like any other enable)
}

void hwave_set(hwave *h, const hwave_cfg *cfg) {
    hwave_cfg n = sane(cfg);
    if (n.enabled && !h->cfg.enabled) { hwave_reset(h); h->fade = 0; h->fade_dir = h->muted ? 0 : 1; }
    h->cfg = n;
}

void hwave_mute(hwave *h) { h->muted = 1; h->fade_dir = -1; }
void hwave_unmute(hwave *h) { h->muted = 0; h->fade_dir = 1; }

static void kick_at(hwave *h, float strength, int wait) {
    hwave_voice *v = &h->v[h->vn]; h->vn = (h->vn + 1) % HWAVE_VOICES;
    *v = (hwave_voice){ .wait = wait < 1 ? 1 : wait, .t = 0, .amp = strength, .ph = 0 };
}

// One voice's next sample (and its envelope, for ducking)
static float voice(hwave_voice *v, float *env) {
    *env = 0;
    if (v->t < 0) return 0;
    if (v->wait > 0) { v->wait--; return 0; }
    if (v->t >= KICK_LEN) { v->t = -1; return 0; }
    float t = v->t++ / (float)HWAVE_RATE;
    float f = KICK_F1 + (KICK_F0 - KICK_F1) * expf(-t / KICK_FALL);
    v->ph += 2.0f * (float)M_PI * f / HWAVE_RATE;
    if (v->ph > 2.0f * (float)M_PI) v->ph -= 2.0f * (float)M_PI;
    // (the last 10 ms fade to zero so the cut at KICK_LEN is silent)
    float tail = clampf((KICK_LEN - v->t) / 480.0f, 0, 1);
    float e = (1.0f - expf(-t / KICK_ATT)) * expf(-t / KICK_DEC) * tail * v->amp;
    *env = e;
    return e * sinf(v->ph);
}

void hwave_process(hwave *h, const int16_t *in, float *out, long frames) {
    if (!h->cfg.enabled) { memset(out, 0, (size_t)frames * 2 * sizeof *out); return; }
    const float g = h->cfg.gain, cap = h->cfg.cap, kmix = h->cfg.kick, bmix = h->cfg.bass;
    for (long i = 0; i < frames; i++) {
        float m = (in[2 * i] + in[2 * i + 1]) * (0.5f / 32768.0f);

        // analysis, on the input as it arrives
        rumble_obs o;
        if (rumble_det_push(&h->det, m, &o)) {
            h->env_to = o.bass;
            if (o.kick > 0) {
                h->kicks++;
                // it started o.ago before this sample; the output is HWAVE_DELAY behind the input
                int back = (int)lrintf(o.ago * HWAVE_RATE);
                kick_at(h, o.kick, HWAVE_DELAY - back);
            }
            for (int k = 0; k < 2; k++) { bq_flush(&h->hp[k]); bq_flush(&h->lp[k]); }
            if (fabsf(h->dc_y) < TINY) h->dc_y = 0;
            if (h->env < TINY) h->env = 0;
            if (h->duck < TINY) h->duck = 0;
        }

        // the bass path, delayed to line up with the thumps
        float b = bq(&h->lp[1], bq(&h->lp[0], bq(&h->hp[1], bq(&h->hp[0], m))));
        float late = h->line[h->li]; h->line[h->li] = b; h->li = (h->li + 1) % HWAVE_DELAY;
        float a = fabsf(late);
        h->peak = a > h->peak ? a : fmaxf(h->peak * PEAK_DEC, PEAK_FLOOR);
        h->env += (h->env_to - h->env) * (h->env_to > h->env ? ENV_ATT : ENV_REL);

        float thump = 0, duck = 0;
        for (int k = 0; k < HWAVE_VOICES; k++) { float e; thump += voice(&h->v[k], &e); if (e > duck) duck = e; }
        h->duck = duck;

        float s = g * (bmix * (late / h->peak) * h->env * (1.0f - DUCK * clampf(duck, 0, 1)) + kmix * thump);
        // DC blocker, then the soft limit: |cap * tanh(x / cap)| < cap, and finite for any x
        float y = s - h->dc_x + DC_R * h->dc_y; h->dc_x = s; h->dc_y = y;
        float v = cap > 0 ? cap * tanhf(y / cap) : 0;

        if (h->fade_dir > 0) { h->fade += 1.0f / HWAVE_RAMP; if (h->fade >= 1) { h->fade = 1; h->fade_dir = 0; } }
        else if (h->fade_dir < 0) { h->fade -= 1.0f / HWAVE_RAMP; if (h->fade <= 0) { h->fade = 0; h->fade_dir = 0; } }
        v = h->fade <= 0 ? 0 : clampf(v * h->fade, -cap, cap);
        out[2 * i] = out[2 * i + 1] = v;
    }
}
