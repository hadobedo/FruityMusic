// late.h - was our audio in a chunk before the game's mixer took it? (passthru.c's writer; tests/passthru_stall.c)
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
//
// The game's decoder fills its ring past the write position (a decode request, 0xB8AC1F..0xB8ACB9, NOTES.md) and commits
// the bytes (0xB8AB13..0xB8AB40) once they are in; the mixer then takes them about 64 ms later (80 ms chunks committed
// with ~64 ms queued). We can only write over committed bytes, so every chunk has to be replaced in that window. Bytes
// the mixer took before our write were the copied station's own audio: that is what the listener hears as a cut.
// Positions are counted in bytes since the stream was found (passthru.c's rt / wt), so they never wrap.
#pragma once
#include <stdint.h>

// chunk [at, at + n) with the mixer at played (read just before the write): skip what it took, write the rest
struct late_cut { uint32_t skip, len; };
static inline struct late_cut late_cut(uint64_t played, uint64_t at, uint32_t n) {
    uint64_t s = played > at ? played - at : 0;
    if (s > n) s = n;
    return (struct late_cut){ (uint32_t)s, n - (uint32_t)s };
}

// Per-30 s counts (byte counts are of the stream's own format: fs bytes a frame)
struct late_stats {
    uint32_t chunks;          // chunks of ours replaced (or meant to be)
    uint32_t late;            // replaced after the mixer had begun them
    uint32_t never;           // never replaced (skipped, or the write failed)
    double late_ms, never_ms; // the game's audio that played instead (ms)
    double lead_min_ms;       // the least time a replacement was ahead of the mixer (ms; < 0: none yet)
    double gap_max_ms;        // the longest time between two looks at one of our streams (ms)
};
static inline void late_reset(struct late_stats *s) { *s = (struct late_stats){ .lead_min_ms = -1 }; }

// one chunk of n bytes replaced with the mixer at played: returns the ms of the game's audio that played (0: in time)
static inline double late_note(struct late_stats *s, uint64_t played, uint64_t at, uint32_t n, unsigned fs) {
    s->chunks++;
    struct late_cut c = late_cut(played, at, n);
    if (c.skip) { double ms = c.skip / (fs * 48.0); s->late++; s->late_ms += ms; return ms; }
    double lead = (at - played) / (fs * 48.0);
    if (s->lead_min_ms < 0 || lead < s->lead_min_ms) s->lead_min_ms = lead;
    return 0;
}
// n bytes committed into a stream of ours that we never wrote over (they play as the game decoded them)
static inline void late_never(struct late_stats *s, uint32_t n, unsigned fs) {
    s->chunks++; s->never++; s->never_ms += n / (fs * 48.0);
}
// a stream of ours not looked at for longer than its ring holds: about ms of the game's audio played (the time away
// less what of ours was queued); its positions can't be told from a lap earlier, so it is found again
static inline void late_lost(struct late_stats *s, double ms) {
    s->chunks++; s->never++; if (ms > 0) s->never_ms += ms;
}
