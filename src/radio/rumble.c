// Bass rumble. Copyright (C) 2026 hadobedo. GPL-3.0-or-later.
// The music is analysed as it is handed over (library audio: to the game's decoder ring in the car, to the speaker
// service on foot, its shakes due the path's lead later) or just after it played (a game station: path 2, due at once,
// nothing added ahead). The detector (rumble_detect.h) is causal, in 5 ms frames, mono:
//  - five bands (~50, ~90, ~180 Hz, ~1, ~5 kHz: 4th-order band-passes) and the whole bass (< 120 Hz, two Butterworth
//    low-passes). The bass bands' power is quadrature energy (y[n-1]^2 + ((y[n] - y[n-2]) / 2 sin w)^2), steady within
//    a frame even when the frame is shorter than one bass cycle, so a held note doesn't look like onsets.
//  - spectral flux per band (the level's rise over 10 ms for bass, 5 ms above), against its own ~1 s average, and the
//    bass level against its peak (held 1 s, then 6 dB/s down: a quieter part after a loud one still has kicks).
//  - a kick classifier: a small net (28 inputs, 16 tanh units, ~470 multiply-adds a frame) on those numbers and their
//    last 20 ms (rumble_obs.feat: flux, bass shape and its change, as a kick's pitch falls and a bass note's doesn't),
//    trained offline on synthetic drums and bass (tests/rumble_train.py; the weights are below). It decides 10..30 ms
//    into a kick, on the first frame over an adaptive threshold (raised when it fires more than ~3.5 times a second),
//    90 ms apart at least, and the kick is dated back to where its bass started rising: library audio (queued 150+ ms
//    ahead) still shakes on the beat; a game station's shakes come that much later (nothing is read ahead).
//  - sustained bass: the bass level's least over the last 60 ms against its own peak (8 s decay: quiet masters still
//    shake), and only while it isn't fading (a kick's tail falls more than ~3 dB in 60 ms).
//  - quiet: under -54 dB of bass or -50 dB in all: nothing.
// A thread shakes the controller through the game's SET_CONTROL_SHAKE native (handler 0x702F3B0 = RVA 0x6C2F3B0, hash
// 0xECA72F2AB74C7793, args {control 0, duration ms, frequency 0..256}; checked in the binary: [args+0x10] <= 0x100,
// control 0 -> the player's pad via 0x2318290), a little ahead of time (a native call runs on the next script frame):
// a kick is a short strong pulse (80 ms, 55..100 % of the strength), steady bass a weaker held buzz (120 ms calls back
// to back, 20..50 %), held off for 180 ms after a kick so the two stay apart. Kicks at most every 60 ms, a buzz only
// once the last shake has run out; nothing while the radio is inactive or the game is paused.
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "rumble.h"
#include "rumble_detect.h"
#include <stdlib.h>
#include "game.h"

#define SHAKE_FN   0x702F3B0ull   // (game fact: SET_CONTROL_SHAKE's handler, natives table: hash 0xECA72F2AB74C7793)
#define CAP        160.0f         // the strongest shake at 100 % (of 256: full is far too strong in the hand)
#define AHEAD      0.035          // a native call takes effect about a script frame later
#define NEV        4096           // 20 s of frames
#define KICK_MS    80
#define BASS_MS    120

// ---- the kick model: written by tests/rumble_train.py (do not edit by hand) ----
// trained on real recordings + 400 synthetic songs (weight 4.0): 2880963 frames (82189 a kick's start, 601203 synthetic); see tests/rumble_train.md
// BEGIN MODEL
static const rumble_model MODEL = {
    .w1 = {
        { 0.342853f, -0.059720f, -0.246373f, 0.087468f, 0.987357f, 0.168123f, 1.404445f, -1.569487f, -0.599572f, 0.155851f, -1.028196f, 1.229162f, 0.243519f, -0.048320f, 0.629253f, -0.071838f, -0.478133f, 0.300931f, 0.146354f, 0.042868f, -0.079761f, 0.235593f, 0.428053f, 0.510410f, -0.069698f, 0.451378f, -0.446580f, 0.136068f },
        { 0.123899f, 0.310813f, 0.199625f, -0.075506f, -0.132412f, 0.022000f, -0.740225f, -0.017139f, -0.914039f, -0.050888f, -0.227950f, -0.683853f, -0.015612f, 0.396463f, 0.546845f, 0.184287f, 0.493733f, 0.280955f, 0.120560f, -0.213486f, 1.144686f, 0.432597f, 0.608237f, 0.232794f, 0.040526f, 0.403701f, -0.032586f, 2.195509f },
        { 1.066040f, 0.143793f, -0.812986f, -0.061915f, 0.213834f, -0.793188f, 1.340771f, -0.246236f, -0.955139f, 0.233653f, 0.682797f, -4.435260f, 0.112557f, 0.858686f, 0.193896f, -0.139010f, -0.311496f, 0.533965f, -0.240703f, -0.297204f, -0.115692f, 0.490246f, 0.017719f, 0.286937f, 0.592184f, -0.328320f, 0.119278f, 0.205288f },
        { -0.491983f, -0.686449f, -0.153254f, 0.013168f, 0.080832f, 0.043436f, -0.935157f, 0.488483f, 0.130915f, -2.926854f, 0.063624f, 1.179986f, -0.105707f, -0.095004f, -0.820344f, -0.406497f, 0.556960f, -1.065377f, -0.317157f, -0.077501f, -0.049007f, 0.094264f, 2.213312f, 0.552200f, -0.703651f, -0.827812f, -0.769246f, -0.057146f },
        { -0.097867f, -0.036282f, -0.091808f, 0.399311f, -0.136809f, 0.215391f, 0.256585f, 1.015203f, 0.138680f, -0.663546f, -0.637785f, -1.071895f, 0.040942f, 0.006413f, 0.563298f, 0.004570f, -0.599543f, 0.038705f, -0.329123f, -0.102540f, -0.420301f, 0.375931f, 0.021821f, 0.071819f, 0.370391f, 0.692247f, -0.087060f, -1.702351f },
        { -0.012226f, 0.488243f, 0.070362f, 0.089949f, -0.223715f, -0.008108f, 0.204347f, 1.233346f, -2.647294f, 5.895978f, 0.903401f, 0.006223f, -0.400869f, -0.395864f, 0.265811f, 0.049389f, -0.197279f, 0.173888f, -0.113083f, -0.153340f, -0.211353f, 0.825546f, -3.498083f, -0.055218f, 0.041724f, 0.225798f, 0.119405f, 0.128710f },
        { -1.335480f, 0.486852f, -0.371935f, -0.354566f, -0.247743f, -0.672334f, 0.421755f, 1.105041f, 0.735108f, 1.519912f, 0.819955f, -1.077231f, 0.520697f, -0.176451f, -1.858024f, 0.540672f, 0.651127f, 0.232619f, -1.545101f, 0.212678f, -0.138953f, -0.639594f, -0.477705f, 0.080421f, 2.032473f, -0.279313f, 1.116074f, -0.029295f },
        { -0.705174f, -0.361177f, 0.259405f, -0.884696f, -0.943057f, 0.291802f, 0.777582f, 2.924053f, -0.467356f, -0.118147f, -0.131340f, 0.538854f, -0.404233f, -0.137306f, 0.364343f, -0.089840f, 0.523933f, -0.233015f, -0.106580f, 0.185174f, -0.639368f, -0.135299f, -2.005203f, -0.263262f, -0.236683f, 0.350243f, -0.357057f, 0.009908f },
        { -1.023852f, 0.386202f, 0.128420f, -0.378787f, -0.087847f, 0.425740f, -0.304523f, 2.466580f, -0.281090f, -0.391989f, -0.637942f, 2.917331f, -0.198091f, -0.421802f, -0.302324f, 0.342059f, 0.061533f, -0.382853f, 0.546910f, -0.077030f, -0.098521f, 0.142655f, -0.737984f, -0.156479f, -0.586604f, -0.440856f, 0.144544f, -0.010901f },
        { -0.840461f, 0.838475f, -0.498879f, -0.316906f, 0.463978f, -0.585550f, -0.174468f, 0.554845f, 5.097054f, 0.653660f, -1.392122f, -0.198043f, 0.510309f, -0.042607f, -0.513563f, -0.610410f, -0.438547f, -0.577087f, -0.717188f, -0.238912f, 0.747104f, -1.979264f, 0.251001f, -0.407357f, 0.244748f, -0.040658f, 0.193723f, -0.063375f },
        { -0.586115f, -0.318092f, 0.526297f, 0.041020f, -0.266292f, 0.925037f, -0.686156f, -1.941566f, -2.747558f, 0.225096f, 0.170538f, 3.671366f, -0.413472f, -0.223270f, -0.178778f, 0.818962f, -0.029427f, 0.040289f, -0.399013f, 0.256679f, -0.129922f, 0.210680f, -0.454669f, -0.442307f, -0.067177f, -0.034283f, 0.588251f, 0.137706f },
        { -0.316208f, 1.056757f, 2.142157f, -0.581633f, 1.006244f, -0.686656f, -1.005269f, -1.912053f, 2.015062f, 0.419699f, 0.559622f, 0.817703f, 0.675255f, -0.247063f, 0.546994f, 0.021407f, 1.260780f, -0.055110f, 0.120752f, -0.915683f, 0.566765f, -0.232499f, 0.077984f, 0.139085f, 0.257131f, -0.700559f, 0.230051f, 0.197175f },
        { -1.426872f, -0.259365f, -0.463655f, -0.084674f, 0.355039f, 0.184984f, 0.252644f, -0.652147f, 1.460042f, -2.178770f, -1.078914f, 2.454500f, 0.026466f, -0.588841f, -0.927728f, 0.048263f, -0.045489f, -0.621060f, -0.058438f, -0.589999f, 0.342956f, -0.411844f, 1.222879f, 0.434380f, -0.178677f, -1.072130f, -0.495149f, -0.261021f },
        { 1.839044f, 1.485915f, 0.482099f, 0.375869f, 0.163275f, 0.125464f, -0.342768f, -0.065673f, 1.596054f, -2.067227f, -0.322933f, -0.683422f, -0.114078f, 0.436002f, 1.534475f, 0.451897f, -0.144347f, 0.950868f, 1.377119f, -0.198231f, -0.249132f, 2.615824f, -1.193784f, 0.397893f, -0.044438f, 0.409223f, 0.076953f, 0.208434f },
        { 0.794972f, -1.238270f, 0.198527f, -0.317252f, -0.388542f, 0.705253f, 0.408099f, 0.778285f, -3.893662f, -0.586568f, 0.290641f, -0.743171f, -0.376953f, 0.943615f, 0.451822f, 0.078368f, 1.251585f, -0.281257f, 0.643552f, 1.190335f, -0.933580f, 1.938547f, -0.809402f, 0.190763f, -0.571072f, -0.046453f, -0.261378f, 0.215710f },
        { 0.278426f, 0.655191f, 0.030905f, -0.508253f, 0.046995f, -0.660135f, 0.046674f, -0.619641f, 0.245360f, 0.449423f, -0.051018f, 0.556305f, -0.232592f, 0.341879f, 0.021672f, 0.353904f, -0.973720f, 0.392394f, -1.287781f, 0.149187f, -0.072294f, -0.113593f, 0.988496f, -1.367372f, 1.621070f, 0.081115f, 0.045718f, -0.103701f },
    },
    .b1 = { 1.773323f, 0.877282f, 2.234021f, -0.240892f, 0.087801f, 0.166588f, -0.683125f, 0.232192f, 2.082338f, -0.073074f, -2.564232f, 1.271774f, 0.632323f, -0.920783f, 0.974949f, -0.821204f },
    .w2 = { 1.963376f, -1.120395f, 1.010400f, 1.252903f, -0.974158f, 1.224157f, 1.486187f, 1.474901f, 1.779604f, -0.919140f, -1.571817f, -1.445862f, -1.301882f, 2.352784f, -1.517970f, 0.953394f },
    .b2 = -2.724436f, .thresh = 0.90f,
};
// END MODEL

// ---- the detector ----
static void bandpass(rd_biquad *f, float fc, float q) {   // RBJ, 0 dB peak
    float w = 2.0f * (float)M_PI * fc / RD_RATE, c = cosf(w), al = sinf(w) / (2.0f * q), a0 = 1 + al;
    f->b0 = al / a0; f->b1 = 0; f->b2 = -al / a0; f->a1 = -2 * c / a0; f->a2 = (1 - al) / a0; f->z1 = f->z2 = 0;
}
static void lowpass(rd_biquad *f, float fc) {             // RBJ, Q = 1/sqrt(2)
    float w = 2.0f * (float)M_PI * fc / RD_RATE, c = cosf(w), al = sinf(w) / (2.0f * 0.70710678f), a0 = 1 + al;
    f->b0 = (1 - c) / 2 / a0; f->b1 = (1 - c) / a0; f->b2 = f->b0; f->a1 = -2 * c / a0; f->a2 = (1 - al) / a0; f->z1 = f->z2 = 0;
}
static inline float bq(rd_biquad *f, float x) { float y = f->b0 * x + f->z1; f->z1 = f->b1 * x - f->a1 * y + f->z2; f->z2 = f->b2 * x - f->a2 * y; return y; }
static float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
static float smooth(float lo, float hi, float x) { float t = clampf((x - lo) / (hi - lo), 0, 1); return t * t * (3 - 2 * t); }

void rumble_det_model(rumble_det *d, const rumble_model *m) { d->m = m; }
void rumble_det_init(rumble_det *d) {
    static const float fc[RD_NB] = { 50, 90, 180, 1000, 5000, 60 }, q[RD_NB] = { 1.2f, 1.2f, 1.0f, 0.7f, 0.7f, 0 };
    memset(d, 0, sizeof *d);
    for (int b = 0; b < RD_NB; b++) {
        for (int k = 0; k < 2; k++) { if (b == RD_LOW) lowpass(&d->f[b][k], 120); else bandpass(&d->f[b][k], fc[b], q[b]); }
        d->qk[b] = b <= RD_LOWMID || b == RD_LOW ? 1.0f / (2.0f * sinf(2.0f * (float)M_PI * fc[b] / RD_RATE)) : 0;
        for (int k = 0; k < RD_HIST; k++) d->hist[b][k] = -100;
    }
    d->peak_db = -60; d->bass_peak = 0.002f; d->armed = 1; d->since_kick = 1000;
    rumble_det_model(d, &MODEL);
}
static float H(const rumble_det *d, int b, int back) { return d->hist[b][(d->hi - 1 - back + 4 * RD_HIST) % RD_HIST]; }

static void frame(rumble_det *d, rumble_obs *o) {
    memset(o, 0, sizeof *o);
    for (int b = 0; b < RD_NB; b++) {   // a near-silent filter rings down into denormal floats (slow): -300 dB is silence
        for (int k = 0; k < 2; k++) { rd_biquad *f = &d->f[b][k]; if (fabsf(f->z1) < 1e-15f && fabsf(f->z2) < 1e-15f) f->z1 = f->z2 = 0; }
        if (fabsf(d->y1[b]) < 1e-15f && fabsf(d->y2[b]) < 1e-15f) d->y1[b] = d->y2[b] = 0;
    }
    double mix = 0;
    for (int b = 0; b < RD_NB; b++) {
        double p = d->acc[b] / RD_HOP; d->acc[b] = 0;
        if (b != RD_SUB && b != RD_BODY) mix += p;   // (the low band already holds them)
        o->db[b] = 10.0f * log10f((float)p + 1e-10f);
    }
    d->n = 0;
    o->mix_db = 10.0f * log10f((float)mix + 1e-10f);
    for (int b = 0; b < RD_NB; b++)   // flux: newest level against 10 ms back (bass) or 5 ms back
        o->rise[b] = clampf(o->db[b] - H(d, b, b == RD_MID || b == RD_HIGH ? 0 : 1), 0, 30);
    float low_rise = 0.5f * (o->rise[RD_SUB] + o->rise[RD_BODY]), wob = 0, recent = -100;
    for (int k = 0; k < 10; k++) wob += fabsf(H(d, RD_LOW, k) - H(d, RD_LOW, k + 1));
    for (int k = 2; k < 20; k++) if (H(d, RD_LOW, k) > recent) recent = H(d, RD_LOW, k);
    // the bass's shape: a kick's pitch falls (~180 Hz then ~50 Hz), a bass note's stays put
    float s1 = o->db[RD_LOWMID] - o->db[RD_LOW], s2 = o->db[RD_SUB] - o->db[RD_BODY];
    float s1_was = H(d, RD_LOWMID, 1) - H(d, RD_LOW, 1), s2_was = H(d, RD_SUB, 1) - H(d, RD_BODY, 1);
    float *f = o->feat;
    f[0] = o->rise[RD_BODY] / 10; f[1] = o->rise[RD_SUB] / 10; f[2] = o->rise[RD_LOWMID] / 10;
    f[3] = o->rise[RD_MID] / 10;  f[4] = o->rise[RD_HIGH] / 10;
    f[5] = log1pf(low_rise / (d->flux_avg + 1));                          // against this song's usual flux
    f[6] = clampf((o->db[RD_LOW] - d->peak_db) / 20, -2, 0);              // bass level against its recent peak
    f[7] = clampf((o->db[RD_LOW] - o->mix_db) / 20, -2, 0);               // bass share of the mix
    f[8] = wob / 100;                                                     // the bass level's wobble over 50 ms
    f[9] = clampf((o->db[RD_LOW] - recent) / 20, -2, 2);                  // new bass against the last 100 ms
    f[10] = clampf(s1 / 20, -2, 2); f[11] = clampf(s2 / 20, -2, 2);
    f[12] = clampf((s1 - s1_was) / 10, -3, 3); f[13] = clampf((s2 - s2_was) / 10, -3, 3);
    f[14] = d->rise1[RD_BODY] / 10; f[15] = d->rise1[RD_SUB] / 10; f[16] = d->rise1[RD_LOWMID] / 10;
    f[17] = d->rise2[RD_BODY] / 10; f[18] = d->rise2[RD_SUB] / 10; f[19] = d->rise2[RD_LOWMID] / 10;
    f[20] = d->rise1[RD_HIGH] / 10;
    f[21] = clampf(o->db[RD_LOW] - H(d, RD_LOW, 0), 0, 30) / 10;          // the bass's rise over 5 ms alone
    float top = -100; for (int k = 0; k < 4; k++) top = fmaxf(top, H(d, RD_LOW, k));
    float fall = H(d, RD_LOW, 11) - o->db[RD_LOW];                         // dB the bass fell over 60 ms (a kick's tail)
    f[22] = clampf((o->db[RD_LOW] - top) / 10, -3, 0);                    // already falling from its peak
    f[23] = clampf((s1 - (H(d, RD_LOWMID, 3) - H(d, RD_LOW, 3))) / 10, -3, 3);   // the shape over 20 ms
    f[24] = clampf((s2 - (H(d, RD_SUB, 3) - H(d, RD_BODY, 3))) / 10, -3, 3);
    f[25] = clampf(H(d, RD_BODY, 2) - H(d, RD_BODY, 4), 0, 30) / 10;      // the flux 15 ms ago
    f[26] = clampf(H(d, RD_SUB, 2) - H(d, RD_SUB, 4), 0, 30) / 10;
    f[27] = clampf(o->db[RD_HIGH] - H(d, RD_HIGH, 3), -30, 30) / 10;     // a click in the last 20 ms
    if (low_rise > 1 && !d->was_rising) d->rise_at = d->frames;           // where the bass last started rising
    d->was_rising = low_rise > 1;
    for (int b = 0; b < RD_NB; b++) { d->hist[b][d->hi] = o->db[b]; d->rise2[b] = d->rise1[b]; d->rise1[b] = o->rise[b]; }
    d->hi = (d->hi + 1) % RD_HIST;
    if (o->db[RD_LOW] >= d->peak_db) { d->peak_db = o->db[RD_LOW]; d->peak_age = 0; }   // held 1 s, then 6 dB/s down
    else if (++d->peak_age > 200) d->peak_db = fmaxf(d->peak_db - 0.03f, fmaxf(o->db[RD_LOW], -60));
    d->flux_avg += (low_rise - d->flux_avg) / 200;                        // ~1 s

    const rumble_model *m = d->m;
    float z = m->b2;
    for (int h = 0; h < RD_HID; h++) {
        float a = m->b1[h];
        for (int k = 0; k < RD_NFEAT; k++) a += m->w1[h][k] * f[k];
        z += m->w2[h] * tanhf(a);
    }
    o->p = 1.0f / (1.0f + expf(-z));
    o->quiet = o->db[RD_LOW] < -54 || o->mix_db < -50;
    o->thresh = m->thresh + 0.3f * (1 - m->thresh) * clampf((d->kick_rate - 3.5f) / 3, 0, 1);   // too many: probably not all kicks
    d->since_kick++;
    // Give a near-miss a small boost within 25 ms of the previous beat interval.
    if (d->last_gap >= 50 && d->last_gap <= 200 && abs(d->since_kick - d->last_gap) <= 5)
        o->thresh *= 0.93f;
    if (o->p < 0.5f * o->thresh) d->armed = 1;
    if (!o->quiet && d->armed && o->p >= o->thresh && d->since_kick >= 18) {
        float lvl = powf(10.0f, (o->db[RD_LOW] - d->peak_db) / 20);
        o->kick = clampf((0.35f + low_rise / 25) * (0.5f + 0.5f * lvl), 0.3f, 1);
        o->ago = fminf((d->frames - d->rise_at) * (RD_HOP / (float)RD_RATE), 0.03f);
        d->last_gap = d->since_kick; d->armed = 0; d->since_kick = 0;
    }
    d->kick_rate = d->kick_rate * expf(-0.005f / 3) + (o->kick > 0 ? 1.0f / 3 : 0);

    float a = sqrtf(powf(10.0f, o->db[RD_LOW] / 10));                    // sustained: the bass's least over 60 ms
    d->bass_peak = fmaxf(fmaxf(a, d->bass_peak * expf(-5.0f / 8000)), 0.002f);
    d->held[d->heldi++ % 12] = a / d->bass_peak;
    float held = 1;
    for (int k = 0; k < 12; k++) held = fminf(held, d->heldi > k ? d->held[k] : 0);
    if (!o->quiet)
        o->bass = powf(held, 0.65f) * smooth(-56, -44, o->db[RD_LOW]) * smooth(-24, -12, o->db[RD_LOW] - o->mix_db)
                * (1 - smooth(1.5f, 4, fall));
    d->frames++;
}
int rumble_det_push(rumble_det *d, float x, rumble_obs *o) {
    for (int b = 0; b < RD_NB; b++) {
        float y = bq(&d->f[b][1], bq(&d->f[b][0], x));
        // (squared in double: a float square of a near-silent band would be denormal, and slow)
        if (d->qk[b] != 0) { double q = (y - d->y2[b]) * d->qk[b]; d->acc[b] += (double)d->y1[b] * d->y1[b] + q * q; d->y2[b] = d->y1[b]; d->y1[b] = y; }
        else d->acc[b] += (double)y * y;
    }
    if (++d->n < RD_HOP) return 0;
    frame(d, o);
    return 1;
}

// ---- the live feed ----
static rumble_log_fn g_log;
static atomic_int g_on, g_strength = 70, g_active, g_lead[2] = { 150, 250 };
static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
static struct ev { double due; float bass, kick; } g_ev[NEV];
static long g_wr, g_rd;   // under g_m
static rumble_det A; static int A_init;   // under g_m
static rumble_obs_fn g_obs; static void *g_obs_ctx;   // under g_m
static atomic_long g_calls, g_kicks, g_kick_calls, g_fails, g_call_ms;
static atomic_int g_thresh_c;   // the kick threshold now, x100 (stats)

static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

void rumble_set(int on, int strength) {
    if (atomic_exchange(&g_on, on != 0) != (on != 0)) rumble_flush();
    atomic_store(&g_strength, strength < 1 ? 1 : strength > 100 ? 100 : strength);
}
void rumble_lead(int car_ms, int foot_ms) { atomic_store(&g_lead[0], car_ms); atomic_store(&g_lead[1], foot_ms); }
void rumble_flush(void) {
    pthread_mutex_lock(&g_m);
    g_rd = g_wr;
    A_init = 0;
    pthread_mutex_unlock(&g_m);
}
void rumble_active(int source) {
    if (atomic_exchange(&g_active, source) != source) rumble_flush();
}
int rumble_station(void) { return atomic_load(&g_on) && atomic_load(&g_active) == RUMBLE_STATION; }
void rumble_observe(rumble_obs_fn fn, void *ctx) { pthread_mutex_lock(&g_m); g_obs = fn; g_obs_ctx = ctx; pthread_mutex_unlock(&g_m); }

void rumble_feed(int path, const int16_t *pcm, long frames) {
    if (!atomic_load(&g_on) || frames <= 0 || path < 0 || path > 2) return;
    // Stock audio is observed as it plays. Only library audio is queued ahead.
    double t0 = now_s() + (path == 2 ? -frames / (double)RD_RATE : atomic_load(&g_lead[path]) / 1000.0);
    pthread_mutex_lock(&g_m);
    if (!atomic_load(&g_on) || atomic_load(&g_active) != (path == 2 ? RUMBLE_STATION : RUMBLE_LIBRARY)) {
        pthread_mutex_unlock(&g_m); return;
    }
    if (!A_init) { rumble_det_init(&A); A_init = 1; }
    for (long i = 0; i < frames; i++) {
        rumble_obs o;
        if (!rumble_det_push(&A, (pcm[2 * i] + pcm[2 * i + 1]) * (0.5f / 32768.0f), &o)) continue;
        double due = t0 + (i + 1) / (double)RD_RATE;
        if (o.kick > 0) atomic_fetch_add(&g_kicks, 1);
        if (g_obs) g_obs(g_obs_ctx, &o, due);
        long w = g_wr;
        if (w - g_rd >= NEV) g_rd = w - NEV + 1;                 // (nobody takes them: the oldest go)
        g_ev[w % NEV] = (struct ev){ o.kick > 0 ? due - o.ago : due, o.bass, o.kick };   // (a kick: when it started)
        g_wr = w + 1;
        atomic_store(&g_thresh_c, (int)(o.thresh * 100));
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
void kwrap_name(const char *name) __attribute__((weak));   // (kwrap.c: the console build only)
static void *thread(void *arg) {
    if (kwrap_name) kwrap_name("rumble");
    (void)arg;
    double last_kick = 0, until = 0, backoff = 0; int fails = 0, said = 0;
    for (;;) {
        usleep(2000);   // (a game station's frames are already due when they arrive: poll often)
        double now = now_s();
        float kick = 0, bass = 0; int any = 0;
        pthread_mutex_lock(&g_m);
        while (g_rd < g_wr && g_ev[g_rd % NEV].due <= now + AHEAD) {
            struct ev *e = &g_ev[g_rd % NEV]; g_rd++;
            if (e->due < now - 0.1) continue;                    // (late: a stall; not shaken out of time)
            if (e->kick > kick) kick = e->kick;
            bass = e->bass; any = 1;
        }
        pthread_mutex_unlock(&g_m);
        if (!any || !atomic_load(&g_on) || !atomic_load(&g_active) || now < backoff) continue;
        float s = atomic_load(&g_strength) / 100.0f;
        int ms = 0, f = 0;
        if (kick > 0 && now - last_kick >= 0.06) {   // (a kick may cut a bass buzz short)
            ms = KICK_MS; f = (int)(CAP * s * (0.55f + 0.45f * kick)); last_kick = now; until = now + KICK_MS / 1000.0;
        } else if (bass > 0.3f && now >= until && now - last_kick >= 0.18) {
            ms = BASS_MS; f = (int)(CAP * s * (0.2f + 0.3f * bass)); until = now + (BASS_MS - 10) / 1000.0;   // (10 ms over: no gap)
        }
        if (!ms) continue;
        if (f < 20) f = 20;
        if (shake(ms, f > 256 ? 256 : f)) {
            if (++fails >= 5) { backoff = now + 5; fails = 0; if (g_log && said++ < 5) g_log("rumble: the shake call keeps failing: again in 5 s"); }
        } else { fails = 0; if (ms == KICK_MS) atomic_fetch_add(&g_kick_calls, 1); }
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
    long calls = atomic_load(&g_calls), kc = atomic_load(&g_kick_calls);
    snprintf(out, n, "rumble %s, strength %d%%, lead car %d ms / foot %d ms, %ld shakes (%ld kick, %ld bass; %ld kicks seen, threshold %.2f), %ld failed, last call %ld ms%s",
             atomic_load(&g_on) ? "on" : "off", atomic_load(&g_strength), atomic_load(&g_lead[0]), atomic_load(&g_lead[1]),
             calls, kc, calls > kc ? calls - kc : 0, atomic_load(&g_kicks), atomic_load(&g_thresh_c) / 100.0,
             atomic_load(&g_fails), atomic_load(&g_call_ms), atomic_load(&g_active) ? "" : " (not active)");
}
