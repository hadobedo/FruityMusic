// When the game's mixer took each frame of a stream, from the play positions passthru sees.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
//
// The mixer takes a stream's ring in grains (256 frames, 5.3 ms) and the TV plays each frame a fixed time after that.
// Passthru reads the play position whenever its loop comes round: usually every millisecond, sometimes 40..150 ms
// late, and the mixer itself sometimes takes a few grains at once. Each reading says "frame pos was taken by time t",
// so t - pos / 48000 is never earlier than the stream's real timeline and is on it when the reading came right after
// a grain. The clock is the lower edge of those readings: late readings (our stalls, the mixer's bursts) don't move
// it. It may creep later by PLAY_RISE between readings that touch it (the game's audio clock against ours), and it
// moves at once when the stream really jumps (a stall of the game's own audio, a seek): a reading far below it, or
// readings all far above it for PLAY_HOLD.
#pragma once

#define PLAY_RATE  48000.0
#define PLAY_GRAIN 256        // frames the mixer takes at a time: a reading right after a take is that grain's start
#define PLAY_RISE  0.0002     // s/s (200 ppm): plenty for two crystal clocks
#define PLAY_JUMP  0.010      // s
#define PLAY_HOLD  0.200      // s
#define PLAY_SETTLE 0.012     // a new stream's clock is trusted after this long (s) and PLAY_MOVES position moves: some
#define PLAY_MOVES  4         // reading came right after a grain (one stall or burst can hide a few)

struct play_clock {
    double base, t, t0, up_min, up_t0, p0;
    int ok, up, seen, moves;
    unsigned jumps;           // times the timeline moved (diagnostics)
};

static inline void play_clock_reset(struct play_clock *c) { *c = (struct play_clock){0}; }

// pos: frames taken from the stream so far, read at t (s, CLOCK_MONOTONIC)
static inline void play_clock_seen(struct play_clock *c, double t, double pos) {
    double o = t - pos / PLAY_RATE;
    if (c->seen && pos != c->p0) c->moves++;
    c->seen = 1; c->p0 = pos;
    if (!c->ok) {   // (a stream found before it plays: it starts when its position first moves)
        if (c->moves) { c->base = o; c->t = c->t0 = t; c->ok = 1; c->up = 0; }
        return;
    }
    if (t > c->t) { c->base += PLAY_RISE * (t - c->t); c->t = t; }
    if (o <= c->base + PLAY_JUMP) {
        c->up = 0;
        if (o < c->base) { if (o < c->base - PLAY_JUMP) c->jumps++; c->base = o; }
        return;
    }
    if (!c->up) { c->up = 1; c->up_t0 = t; c->up_min = o; }
    else if (o < c->up_min) c->up_min = o;
    if (t - c->up_t0 >= PLAY_HOLD) { c->base = c->up_min; c->up = 0; c->jumps++; }
}

// a new stream's first readings may all have come a while after a grain: its frames wait until this
static inline int play_clock_ready(const struct play_clock *c) { return c->ok && c->moves >= PLAY_MOVES && c->t - c->t0 >= PLAY_SETTLE; }

// when frame pos (counted as in play_clock_seen) was taken by the mixer
static inline double play_clock_at(const struct play_clock *c, double pos) {
    return c->base + (pos + PLAY_GRAIN) / PLAY_RATE;
}
