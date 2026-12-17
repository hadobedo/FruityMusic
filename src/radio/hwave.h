// DualSense haptics waveform: music in, an actuator waveform out. Copyright (C) 2026 hadobedo. GPL-3.0-or-later.
// FruityMusic's HD Haptics (haptics.c) runs it; experiments/haptics/ has its CLI and tests.
//
// In: 48 kHz interleaved stereo int16 (what the radio already handles). Out: 48 kHz interleaved stereo float, the same
// signal on both actuators, never louder than cfg.cap (at most HWAVE_CAP_MAX).
//
// The waveform is the music's bass (25..120 Hz, levelled to its own recent peak) gated by the real detector's sustained
// bass (src/radio/rumble_detect.h, the trained one rumble.c uses), with a short pitch-dropping thump on every kick it
// finds, the bass ducked under it. The detector decides 10..30 ms into a kick and says how far back it started, so the
// whole output runs HWAVE_DELAY late and the thump lands where the kick began.
//
// Off by default: a zeroed config, or hwave_defaults(), gives silence (exact zeros) until enabled is set.
// Portable C11, no threads, no clock, no allocation. Deterministic: the same input gives the same output.
#pragma once
#include <stdint.h>
#include "rumble_detect.h"

#define HWAVE_RATE    48000
#define HWAVE_DELAY   1440      // 30 ms: the detector's furthest back-dating of a kick (rumble_obs.ago <= 0.03)
#define HWAVE_RAMP    240       // 5 ms fades for mute, unmute and enable
#define HWAVE_CAP_MAX 0.5f      // no config goes past this (full scale is 1.0)
#define HWAVE_VOICES  2

typedef struct {
    int   enabled;   // 0 (default): zeros out, nothing analysed
    float gain;      // 0..1 before the cap (default 0.7)
    float cap;       // output peak, 0..HWAVE_CAP_MAX (default 0.3); a soft limit, never exceeded
    float bass;      // the continuous bass's share 0..1 (default 0.6)
    float kick;      // the kick thump's share 0..1 (default 1.0)
} hwave_cfg;

typedef struct { float b0, b1, b2, a1, a2, z1, z2; } hwave_bq;
typedef struct { int wait, t; float amp, ph; } hwave_voice;   // wait > 0: starts in that many samples; t < 0: idle

typedef struct {
    hwave_cfg cfg;
    rumble_det det;
    hwave_bq hp[2], lp[2];      // the bass path: 4th-order 25 Hz high-pass, 4th-order 120 Hz low-pass
    float line[HWAVE_DELAY]; int li;
    float peak, env, env_to;    // the bass's level (for levelling), its gate now and where it is heading
    hwave_voice v[HWAVE_VOICES]; int vn;
    float duck;                 // the kick thump's envelope now (ducks the bass)
    float dc_x, dc_y;           // DC blocker
    float fade; int fade_dir;   // 0..1 output fade; -1 muting, +1 unmuting
    int muted;
    long kicks;                 // kicks the detector found since the last reset (stats, tests)
} hwave;

hwave_cfg hwave_defaults(void);   // the defaults above, enabled = 0
void hwave_init(hwave *h, const hwave_cfg *cfg);   // cfg NULL: defaults
// New settings, clamped to their ranges. Turning on from off starts clean (a reset) and fades in.
void hwave_set(hwave *h, const hwave_cfg *cfg);
void hwave_reset(hwave *h);       // forget all audio (a skip, a seek, a new song): zeros at once, keeps settings and mute
void hwave_mute(hwave *h);        // fade out over HWAVE_RAMP, then exact zeros; the analysis keeps running
void hwave_unmute(hwave *h);      // fade back in over HWAVE_RAMP
// frames stereo frames: in[2 * frames] int16, out[2 * frames] float. in and out must not overlap.
void hwave_process(hwave *h, const int16_t *in, float *out, long frames);
