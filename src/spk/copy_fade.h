// copy_fade.h - the controller's copy of our station, getting out of the car while the car plays on (a parked car,
// Settings "On foot" Off): the copy fades out over COPY_FADE_OUT instead of stopping, and fades back up if you get
// back in before it's done. Pure (no I/O), so tests/handover.c can drive it; spk.c applies it.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
//
// The copy is on the TV's timeline (copy_clock.h), so the fade starts on the controller when the TV gets to the frame
// you got out on. (A copy that keeps playing at a level set by the distance to the parked car could replace the fade:
// not built. The game's own "radio off" for a moment as you get out counts as getting out.)
#pragma once
#include <stdint.h>

#define COPY_FADE_OUT 19200   // 400 ms

struct copy_fade { long x; int out; };   // x: frames of level left (COPY_FADE_OUT: full, 0: silent); out: fading out

static inline void copy_fade_init(struct copy_fade *f) { f->x = COPY_FADE_OUT; f->out = 0; }

// last: the mode used so far (2: the car copy), want: the mode wanted now, can: the copy still gets our station's audio
// (its stream fed, not paused). The mode to use: 2 while fading out; want once it's silent.
static inline int copy_fade_mode(struct copy_fade *f, int last, int want, int can) {
    if (want == 2) { f->out = 0; return 2; }
    if (last == 2 && want == 0 && can && f->x > 0) { f->out = 1; return 2; }
    f->out = 0; f->x = COPY_FADE_OUT;   // (silent, or nothing to fade: the next copy starts at full level)
    return want;
}

// the level over these frames (interleaved stereo): down while fading out, back up otherwise
static inline void copy_fade_apply(struct copy_fade *f, int16_t *pcm, long frames) {
    for (long i = 0; i < frames; i++) {
        if (f->out) { if (f->x > 0) f->x--; }
        else if (f->x < COPY_FADE_OUT) f->x++;
        if (f->x == COPY_FADE_OUT) continue;
        float u = (float)f->x / COPY_FADE_OUT, g = u * u * (3 - 2 * u);
        pcm[2 * i] = (int16_t)(pcm[2 * i] * g); pcm[2 * i + 1] = (int16_t)(pcm[2 * i + 1] * g);
    }
}
static inline int copy_fade_done(const struct copy_fade *f) { return f->out && f->x <= 0; }
