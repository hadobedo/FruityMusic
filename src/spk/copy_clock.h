// Keep the controller's copy of the game radio on the TV's timeline, across two audio clocks.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
//
// Every tee frame comes with when the game's mixer took it (passthru, play_clock.h), so when the TV plays it is that
// plus a fixed latency. Each frame should leave the service's queue at that time plus the target (the user's offsets,
// spk.c). The service plays at the controller's clock, so a frame sent now leaves when what is queued before it has
// played: that is the model below (tail), checked against the service's queue level 20 times a second.
//   - The resampler's rate follows the error between the two (a slow, slew-limited PI loop): that takes care of the
//     two clocks drifting apart, about ±0.1..0.3 %. How the frames arrive (bursts, passthru stalls) doesn't change
//     the error, so it doesn't move the rate.
//   - Off by more than COPY_HARD (a start, a gap between clips, the queue ran dry, the target changed): realigned at
//     once, by dropping input that is late or putting silence before input that is early (copy_clock_align).
#pragma once
#include <stdint.h>

#define COPY_RATE  48000.0
#define COPY_PRIME 4320      // 90 ms: the least time from the game taking a frame to the copy leaving the queue
#define COPY_PORT_MS 32      // (the old buffer accounting's 1536 frames: car_lead_ms keeps its meaning)
#define COPY_IN    1000
#define COPY_START 4800      // a flushed service stream waits for 100 ms queued before it plays (mix.h)
#define COPY_GRAIN 256       // the service takes its queue a grain (5.3 ms) at a time (mix.h)
#define COPY_IDLE  2.5       // s dry: the service drops the stream (mix.h: 3 s)
#define COPY_HARD  0.008     // s: off by more is a discontinuity, realigned at once
#define COPY_EXACT 0.0005    // s: how close a (re)start lines up
#define COPY_TRIM  0.003     // the rate's long-term part (the clocks' difference): at most 0.3 %
#define COPY_RANGE 0.004     // the rate in all
#define COPY_SLEW  0.0005    // per s: the rate moves at most 500 ppm a second (inaudible)
#define COPY_KP    0.25      // rate per s of error
#define COPY_KI    0.02      // rate per s of error per s (with KP: settles in ~15 s, a little under critical damping)
#define COPY_TAIL  0.2       // each queue reading pulls the model this far toward it
#define COPY_EF    0.05      // the error's smoothing per reading
#define COPY_CALM  2.0       // s after a realign: what is left over is an offset, not drift (the integral waits)

struct copy_clock {
    double step, phase; int16_t last[2]; int started;   // the resampler
    double rate, integ, err; int have_err;                // the servo (rate = step - 1)
    double tail; long queued; int playing, dry;           // when the next frame sent leaves the service's queue
    double stat_t, calm;
};

static inline void copy_clock_init(struct copy_clock *c) { *c = (struct copy_clock){ .step = 1.0 }; }
// the service dropped its queue (a flush, a route change, a new connection): it waits for COPY_START again
static inline void copy_clock_flushed(struct copy_clock *c) { c->playing = 0; c->queued = 0; c->have_err = 0; c->dry = 0; }

static inline double copy_clock_next(struct copy_clock *c, double now) {
    if (c->playing && now - c->tail > COPY_IDLE) copy_clock_flushed(c);
    if (!c->playing) return now + (c->queued + COPY_GRAIN / 2) / COPY_RATE;
    double soonest = now + COPY_GRAIN / 2 / COPY_RATE;   // (an empty queue: out at the next grain)
    return c->tail > soonest ? c->tail : soonest;
}
// m frames sent at now (audio or silence)
static inline void copy_clock_sent(struct copy_clock *c, double now, long m) {
    double next = copy_clock_next(c, now);
    if (c->playing) { c->tail = next + m * c->step / COPY_RATE; return; }   // (locked: a frame lasts step / 48000)
    c->queued += m;
    if (c->queued >= COPY_START) { c->playing = 1; c->tail = now + (c->queued + COPY_GRAIN / 2) / COPY_RATE; }
}

// A queue reading: level frames queued at t; due = when the next input frame should leave the queue. 1: *err is the
// error it measured (s, > 0: the controller is late), and the rate has been updated.
static inline int copy_clock_stat(struct copy_clock *c, double t, unsigned level, double due, double *err) {
    if (!c->playing) return 0;
    double meas = t + (level + COPY_GRAIN / 2) / COPY_RATE;   // (a reading falls between two grains: half a grain)
    double dt = t - c->stat_t; dt = dt < 0 ? 0 : dt > 0.2 ? 0.2 : dt;
    c->stat_t = t;
    if (level < COPY_GRAIN) { c->tail = meas; c->have_err = 0; c->calm = t + COPY_CALM; c->dry = 1; return 0; }   // ran dry: copy_clock_align's job
    c->tail += COPY_TAIL * (meas - c->tail);
    double e = c->tail - due;
    *err = meas - due;
    if (!c->have_err) { c->err = e; c->have_err = 1; return 1; }
    c->err += COPY_EF * (e - c->err);
    if (t >= c->calm) c->integ += COPY_KI * c->err * dt;   // (after a dry queue the audio lands anywhere in a grain)
    c->integ = c->integ > COPY_TRIM ? COPY_TRIM : c->integ < -COPY_TRIM ? -COPY_TRIM : c->integ;
    double want = COPY_KP * c->err + c->integ, d;
    want = want > COPY_RANGE ? COPY_RANGE : want < -COPY_RANGE ? -COPY_RANGE : want;
    d = want - c->rate;
    d = d > COPY_SLEW * dt ? COPY_SLEW * dt : d < -COPY_SLEW * dt ? -COPY_SLEW * dt : d;
    c->rate += d;
    c->step = 1.0 + c->rate;
    return 1;
}

// Before sending input whose first frame is due at due: > 0 that many frames of silence first (it is early), < 0 drop
// that many input frames (late), 0 on time (within thr: COPY_HARD while playing, COPY_EXACT to start or after the queue
// ran dry). Ask again after
// acting on it. A service stream that isn't playing yet (it waits for COPY_START) is started with silence first: our
// target can be under its 100 ms, and audio sent before it plays would start late (so it is dropped while the silence
// plays instead).
static inline long copy_clock_align(struct copy_clock *c, double now, double due, double thr) {
    if (c->playing && c->tail < now) c->dry = 1;
    if (c->dry) thr = COPY_EXACT;   // (it ran dry: there is a gap in the controller's audio, line up exactly)
    double off = copy_clock_next(c, now) - due;
    if (!c->playing) {
        c->started = 0;
        long need = COPY_START - c->queued, early = off < 0 ? (long)((-off > 0.6 ? 0.6 : -off) * COPY_RATE + 0.5) : 0;
        c->have_err = 0;
        return early > need ? early : need;
    }
    if (off <= thr && off >= -thr) { c->dry = 0; return 0; }
    c->have_err = 0; c->calm = now + COPY_CALM;
    c->started = 0;   // (the resampler starts again on the frame after the cut, not a blend across it)
    if (off > 0) return -(long)(off * COPY_RATE + 0.5);
    off = -off > 0.6 ? 0.6 : -off;
    return (long)(off * COPY_RATE + 0.5);
}

// At most COPY_IN input frames and 1024 output frames. Carry the fractional position and
// previous sample across TCP packets so a rate change doesn't cut or repeat a whole block.
static inline long copy_clock_pcm(struct copy_clock *c, const int16_t *in, long n, int16_t *out) {
    if (!n) return 0;
    if (!c->started) { c->phase = 1.0; c->started = 1; }
    long count = 0;
    double pos = c->phase;
    for (; pos <= n; pos += c->step) {
        long i = (long)pos;
        const int16_t *a = i ? in + 2 * (i - 1) : c->last;
        const int16_t *b = i < n ? in + 2 * i : a;
        double f = pos - i;
        out[2 * count] = (int16_t)(a[0] + (b[0] - a[0]) * f);
        out[2 * count + 1] = (int16_t)(a[1] + (b[1] - a[1]) * f);
        count++;
    }
    c->last[0] = in[2 * (n - 1)];
    c->last[1] = in[2 * (n - 1) + 1];
    c->phase = pos - n;
    return count;
}
