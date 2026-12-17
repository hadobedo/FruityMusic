// handover.h - our station's sound moves to a new stream (the next clip of the station the game copied for ours, or
// the parked car's sound requested again): which stream to feed, and where in our music the new one starts so the
// music runs on without a skip, a repeat or the copied station's own audio leaking in. Only decisions and
// bookkeeping (no game reads), so tests/handover.c can drive it; passthru.c follows the streams and does the writes.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
//
// What the game does (radio-parked-3.log, 62287..62289, and the in-car runs before it): the request that held our
// stream is let go (its slot pair cleared), ~50 ms later the station's next request shows up in another pair, with
// a decoder that has not committed anything yet (found "play 0 write 0", 62..149 ms after the request), often two at
// once (the clip that plays and the one after it, primed). The decoder position is not carried over: every new
// stream starts at 0. So the music can only run on if we start the new stream where the old one stopped:
//   - the old stream still playing out what it was given (it got its last commit, the voice plays the ring dry): the
//     new one continues from our queue (after the last frame the old one got);
//   - the old one cut short (it stopped moving with frames of ours unplayed, or vanished): the new one gets those
//     frames again, from the frame after the last one the old one played;
//   - the new one is filled at once from its play position (what the game committed into it before we took it,
//     the copied station's audio, never plays), and fades in over HV_FADE frames (it starts out of silence).
#pragma once
#include <stdint.h>

#define HV_REC     48        // commits remembered per stream (a 160 ms ring holds at most a few)
#define HV_FADE    144       // 3 ms: a new stream fades in from silence
#define HV_PLAYING 0.030     // (s) a stream whose play position moved this recently is playing
#define HV_STALL   0.060     // (s) the stream we feed hasn't moved this long while another of ours has: that one plays
#define HV_GRAIN   (256 / 48000.0)   // the mixer takes a grain (5.3 ms) at a time

struct hv_rec { uint64_t at; uint32_t n; long q; uint32_t got; };   // ring bytes at..at+n (counted since the stream
                                                                    // was found) got queue frames q..q+got, then silence
struct hv_stream {
    int idx, sidx, fs;                // our index for it, the game's slot index (logs), bytes a frame
    struct hv_rec rec[HV_REC]; int nrec, head;
    uint64_t rt, end;                 // bytes played (last seen); bytes committed with our audio (the last commit's end)
    double t_adv;                     // when its play position last moved (0: not since it was fed)
    int alive;                        // still followed
};
struct handover {
    struct hv_stream cur, prev;       // the stream fed; the one before it (followed while it plays out)
    long origin;                      // the queue frame cur's audio starts at
    int started;                      // cur's play position moved since it was taken
    int fade;                         // frames of fade-in left (on cur)
    int refilled;                     // cur was filled again from an earlier frame (hv_refill: once)
    double t_take;                    // when cur was taken
    unsigned n;                       // handovers (diagnostics)
};

static inline void hv_init(struct handover *h) {
    *h = (struct handover){0};
    h->cur.idx = h->prev.idx = -1;
}

// the queue frame after the last one stream s had played at byte rt (its frames of silence don't count)
static inline long hv_frame_at(const struct hv_stream *s, uint64_t rt) {
    if (!s->nrec) return -1;
    int first = (s->head - s->nrec + HV_REC) % HV_REC;
    const struct hv_rec *a = &s->rec[first];
    if (rt <= a->at) return a->q;
    for (int k = 0; k < s->nrec; k++) {
        const struct hv_rec *r = &s->rec[(first + k) % HV_REC];
        if (rt < r->at + r->n) {
            if (rt < r->at) return r->q;
            uint64_t off = (rt - r->at) / (uint64_t)s->fs;
            return r->q + (long)(off < r->got ? off : r->got);
        }
    }
    const struct hv_rec *z = &s->rec[(s->head - 1 + HV_REC) % HV_REC];
    return z->q + (long)z->got;
}

static inline int hv_playing(const struct hv_stream *s, double now) {
    return s->idx >= 0 && s->alive && s->t_adv > 0 && now - s->t_adv < HV_PLAYING;
}

// where the stream taken now starts in our queue (rd: the queue's read position now): see the top of the file
static inline long hv_origin(const struct handover *h, long rd, double now) {
    const struct hv_stream *p = &h->prev;
    if (p->idx < 0 || !p->nrec || hv_playing(p, now)) return rd;
    long f = hv_frame_at(p, p->rt);
    return f >= 0 && f < rd ? f : rd;
}

// stream idx (slot sidx, fs bytes a frame) is the one fed from now: returns the queue frame its audio starts at
static inline long hv_take(struct handover *h, int idx, int sidx, int fs, long rd, double now) {
    if (h->cur.idx >= 0) { h->prev = h->cur; h->n++; }
    h->cur = (struct hv_stream){ .idx = idx, .sidx = sidx, .fs = fs, .alive = 1 };
    h->started = 0; h->fade = HV_FADE; h->t_take = now; h->refilled = 0;
    h->origin = hv_origin(h, rd, now);
    return h->origin;
}

// n ring bytes at position at (counted as rt) got queue frames q..q+got (got < n / fs: silence after them)
static inline void hv_fed(struct handover *h, int idx, uint64_t at, uint32_t n, long q, uint32_t got) {
    struct hv_stream *s = &h->cur;
    if (idx != s->idx || !s->alive || !n) return;
    if (s->nrec && at < s->end) {   // written again (a fill over what an earlier pass wrote): forget what it covers
        while (s->nrec && s->rec[(s->head - 1 + HV_REC) % HV_REC].at >= at) { s->head = (s->head - 1 + HV_REC) % HV_REC; s->nrec--; }
        if (s->nrec) {
            struct hv_rec *z = &s->rec[(s->head - 1 + HV_REC) % HV_REC];
            if (z->at + z->n > at) { z->n = (uint32_t)(at - z->at); if (z->got > z->n / (uint32_t)s->fs) z->got = z->n / (uint32_t)s->fs; }
        }
    }
    s->rec[s->head] = (struct hv_rec){ at, n, q, got };
    s->head = (s->head + 1) % HV_REC;
    if (s->nrec < HV_REC) s->nrec++;
    s->end = at + n;
}

// the queue position after the last frame cur got (where the queue is if nothing else took from it)
static inline long hv_q_end(const struct handover *h) {
    const struct hv_stream *s = &h->cur;
    if (!s->nrec) return h->origin;
    const struct hv_rec *z = &s->rec[(s->head - 1 + HV_REC) % HV_REC];
    return z->q + (long)z->got;
}

// stream idx has played rt bytes (seen at now). 1: it is cur and this is its first move since it was taken
static inline int hv_seen(struct handover *h, int idx, uint64_t rt, double now) {
    struct hv_stream *s = idx == h->cur.idx ? &h->cur : idx == h->prev.idx ? &h->prev : 0;
    if (!s || !s->alive) return 0;
    int moved = rt > s->rt;
    if (moved) s->t_adv = now;
    s->rt = rt;
    if (s == &h->cur && moved && !h->started) { h->started = 1; return 1; }
    return 0;
}

// stream idx isn't followed any more (its ring dropped)
static inline void hv_gone(struct handover *h, int idx) {
    if (idx == h->cur.idx) h->cur.alive = 0;
    if (idx == h->prev.idx) h->prev.alive = 0;
}

// cur not playing yet, and the one before it has stopped short of what it was given (it was still playing out when
// cur was taken): cur must start earlier. Returns the queue frame to fill cur from again (hv_refill), or -1.
static inline long hv_recheck(const struct handover *h, double now) {
    const struct hv_stream *p = &h->prev;
    if (h->started || h->refilled || p->idx < 0 || !p->nrec || hv_playing(p, now)) return -1;
    if (p->alive && p->t_adv > 0 && now - p->t_adv < HV_STALL) return -1;   // (a short pause in its moves)
    long f = hv_frame_at(p, p->rt);
    return f >= 0 && f < h->origin ? f : -1;
}
// cur is filled again from queue frame f (ok: the queue went back there; else it goes on as it was)
static inline void hv_refill(struct handover *h, long f, int ok) {
    h->refilled = 1;
    if (!ok) return;
    h->origin = f; h->cur.nrec = 0; h->cur.end = 0; h->fade = HV_FADE;
}

// the gap the game left between the two (s): the old one's last move to the new one's first, less a grain
static inline double hv_gap(const struct handover *h) {
    if (h->prev.idx < 0 || h->prev.t_adv <= 0 || h->cur.t_adv <= 0) return 0;
    double g = h->cur.t_adv - h->prev.t_adv - HV_GRAIN;
    return g > 0 ? g : 0;
}

// fade-in over the first HV_FADE frames fed to cur after it was taken (interleaved stereo or mono)
static inline void hv_fade(struct handover *h, int16_t *pcm, long frames, int ch) {
    for (long i = 0; i < frames && h->fade > 0; i++, h->fade--) {
        float x = (float)(HV_FADE - h->fade) / HV_FADE, g = x * x * (3 - 2 * x);
        for (int c = 0; c < ch; c++) pcm[ch * i + c] = (int16_t)(pcm[ch * i + c] * g);
    }
}

// Which of our streams to feed. c[i]: ok (followed), ours (our station's), ch, t_adv (its last move, 0 none), spare
// (a stream whose request is gone, followed while it plays out: only when nothing else of ours is there).
struct hv_cand { int ok, ours, ch, spare; double t_adv; };
static inline int hv_pick(const struct hv_cand *c, int n, int cur, double now) {
    int stereo = 0, fresh = 0;
    for (int i = 0; i < n; i++) if (c[i].ok && c[i].ours) { if (c[i].ch == 2) stereo = 1; if (!c[i].spare) fresh = 1; }
    if (cur >= 0 && cur < n && c[cur].ok && c[cur].ours && (c[cur].ch == 2 || !stereo) && !(c[cur].spare && fresh)) {
        int stalled = c[cur].t_adv <= 0 || now - c[cur].t_adv > HV_STALL;
        int other = -1;
        for (int i = 0; i < n && stalled; i++)
            if (i != cur && c[i].ok && c[i].ours && !c[i].spare && c[i].ch >= c[cur].ch && c[i].t_adv > 0 && now - c[i].t_adv < HV_PLAYING &&
                (other < 0 || c[i].t_adv > c[other].t_adv)) other = i;
        return other >= 0 ? other : cur;
    }
    int best = -1;
    for (int i = 0; i < n; i++) {
        if (!c[i].ok || !c[i].ours || (stereo && c[i].ch != 2) || (fresh && c[i].spare)) continue;
        if (best < 0) { best = i; continue; }
        int pi = c[i].t_adv > 0 && now - c[i].t_adv < HV_PLAYING, pb = c[best].t_adv > 0 && now - c[best].t_adv < HV_PLAYING;
        if (pi && (!pb || c[i].t_adv > c[best].t_adv)) best = i;   // (one that plays over one that waits; else the first)
    }
    return best;
}

// Which station is ours to feed, after the radio was read (only: ours, 0 any; on / cur: the player's radio and its
// station, cur 0 while getting out; keep: on foot, a parked car plays ours, pt_keep). The car you get out of, or the
// parked one, stays ours through the game's "radio off, tuned 0" and the on-foot radio coming on with another station.
static inline uint64_t hv_station(uint64_t station, uint64_t only, int on, uint64_t cur, int keep) {
    if (only && on && cur && cur != only && !keep) station = 0;          // tuned to another station
    if (on && cur && cur != station && (!only || cur == only)) station = cur;
    if (keep && only) station = only;
    return station;
}
