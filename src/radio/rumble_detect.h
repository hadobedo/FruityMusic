// Bass rumble's detector on its own: no thread, no clock, no controller. rumble.c runs it on the music as it is handed
// over; tests/rumble.c and benchmarks call it directly (or watch the live one through rumble_observe).
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later.
//
// Causal and frame-by-frame: a frame is 5 ms (240 samples at 48 kHz) and everything it reports is known when its last
// sample is in. No lookahead, no FFT, no overlapping windows. Per sample: 12 biquads (5 bands + the whole bass).
#pragma once
#include <stdint.h>

#define RD_RATE  48000
#define RD_HOP   240          // 5 ms
#define RD_NFEAT 28           // the kick classifier's inputs (rumble_obs.feat), see rumble.c
#define RD_HID   16           // its hidden units
#define RD_HIST  24           // frames of band level kept (120 ms)

enum { RD_SUB, RD_BODY, RD_LOWMID, RD_MID, RD_HIGH, RD_LOW, RD_NB };   // ~50 Hz, ~90 Hz, ~180 Hz, ~1 kHz, ~5 kHz, all < 120 Hz

typedef struct {
    float db[RD_NB];          // band level this frame (dB, a full-scale sine is about -3)
    float rise[RD_NB];        // spectral flux: positive level change (dB; 10 ms for the bass bands, 5 ms above)
    float mix_db;             // all bands together
    float feat[RD_NFEAT];     // classifier inputs
    float p;                  // kick probability (logistic model)
    float thresh;             // the kick threshold now (adaptive)
    float kick;               // > 0 on the frame a kick fires: its strength 0.3..1
    float ago;                // with kick: how long ago (s) it seems to have started (shakes are back-dated by this)
    float bass;               // sustained bass 0..1 (held at least 60 ms, quiet-gated)
    int   quiet;              // 1: too quiet to shake at all
} rumble_obs;

typedef struct { float b0, b1, b2, a1, a2, z1, z2; } rd_biquad;
// The kick classifier: one hidden layer (tanh), a logistic output; inputs as they are (standardising is folded in)
typedef struct { float w1[RD_HID][RD_NFEAT], b1[RD_HID], w2[RD_HID], b2, thresh; } rumble_model;

typedef struct {
    rd_biquad f[RD_NB][2];
    float qk[RD_NB], y1[RD_NB], y2[RD_NB];   // quadrature energy for the narrow bass bands (no ripple within a 5 ms frame)
    double acc[RD_NB]; int n;
    float hist[RD_NB][RD_HIST]; int hi;       // band levels, newest at hist[b][(hi - 1) % RD_HIST]
    float rise1[RD_NB], rise2[RD_NB];         // the last two frames' flux
    float flux_avg, peak_db, bass_peak, held[12]; int heldi;
    float kick_rate; int since_kick, last_gap, armed, frames, rise_at, was_rising, peak_age;
    const rumble_model *m;                    // rumble_det_init: the built-in one
} rumble_det;

void rumble_det_init(rumble_det *d);
// Another model, for training and comparisons (it must outlive d)
void rumble_det_model(rumble_det *d, const rumble_model *m);
// One mono sample (-1..1). Returns 1 when it completes a frame, with *o filled.
int  rumble_det_push(rumble_det *d, float x, rumble_obs *o);

// Test / benchmark only: every frame the live rumble_feed analyses, with when it is (or was) heard
// (CLOCK_MONOTONIC seconds). Runs under rumble.c's lock on the feeding thread: return quickly, call no rumble_*.
// NULL turns it off.
typedef void (*rumble_obs_fn)(void *ctx, const rumble_obs *o, double due);
void rumble_observe(rumble_obs_fn fn, void *ctx);
