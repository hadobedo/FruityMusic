// The car copy against the TV, offline. Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
//
// The game's mixer takes 256-frame grains on its own clock, sometimes a few at once (mixer bursts). Passthru reads the
// play position every millisecond or so, with stalls of 12..40 ms and 40..150 ms, and tags what it copies with
// play_clock.h. Clips end now and then, back to back or with a gap. The car copy (the same steps as spk.c's car path)
// sends it to a model of the speaker service, which plays 256-frame grains on the controller's clock (skewed).
// Every frame the controller plays is checked against when the TV plays it (plus the target), and every rate change
// against the slew limit.
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/radio/play_clock.h"
#include "../src/spk/copy_clock.h"

static uint64_t g_rng;
static double rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return (g_rng >> 11) / 9007199254740992.0; }

// the game: where each source frame really is on the TV's timeline (frames of one clip are back to back)
#define SEGS 4096
static struct { double j0, t0, rate; } seg[SEGS];
static int nseg, sfind;
static double truth(double j) {   // when the mixer took frame j (on the game's clock, no bursts)
    if (sfind >= nseg || j < seg[sfind].j0) sfind = 0;
    while (sfind + 1 < nseg && j >= seg[sfind + 1].j0) sfind++;
    return seg[sfind].t0 + (j - seg[sfind].j0) / seg[sfind].rate;
}

// the tee (as passthru's: frames with when the mixer took them)
#define TCAP 16384
static double tq_src[TCAP], tq_due[TCAP]; static long twr, trd;
// the service's queue: each output frame's source frame (NAN: silence or a fade ramp)
#define RCAP 48000
static double sq[RCAP]; static long shead, scount;

// passthru's side of one clip: its play clock, frames taken by the mixer / seen by passthru / held for the clock
struct clip { struct play_clock clk; double taken, seen, fifo_pos; long fifo; };
// a pass of passthru's loop at t: read the play position, put what played in the tee (mix_out)
static void poll(struct clip *g, double t, double gj) {
    play_clock_seen(&g->clk, t, g->taken);
    if (g->taken > g->seen) { if (!g->fifo) g->fifo_pos = g->seen; g->fifo += (long)(g->taken - g->seen); g->seen = g->taken; }
    if (!g->fifo || !play_clock_ready(&g->clk)) return;
    double j0 = gj - (g->taken - g->fifo_pos), due = play_clock_at(&g->clk, g->fifo_pos);
    for (long i = 0; i < g->fifo; i++) { long k = twr % TCAP; tq_src[k] = j0 + i; tq_due[k] = due + i / 48000.0; twr++; }
    if (twr - trd > TCAP) trd = twr - TCAP;
    g->fifo = 0;
}

struct result { double err_min, err_max, err_abs_max, rate_min, rate_max, slew_max, rate_sum; long rate_n, frames, dry, realigns, big_gaps; };

// stalls: passthru's 40..150 ms stalls on (the 12..40 ms ones and the mixer's bursts are always on)
static struct result run(double spk_ppm, double game_ppm, double target_ms, double seconds, int clips, int stalls, unsigned seed) {
    g_rng = 0x9E3779B97F4A7C15ull ^ seed;
    struct result r = { 1e9, -1e9, 0, 1, -1, 0, 0, 0, 0, 0, 0, 0 };
    const double settle = 60, D = target_ms / 1000, grate = 48000 * (1 + game_ppm * 1e-6), Tg = COPY_GRAIN / (48000 * (1 + spk_ppm * 1e-6));
    nseg = 0; sfind = 0; twr = trd = 0; shead = scount = 0;
    // the game
    double gj = 0;                                   // source frames taken so far (all clips)
    struct clip g = {0};
    double clip_t0 = 1.0, clip_end = clips ? 1.0 + 20 + 40 * rnd() : 1e18, tr_stall = 0;
    long grain = 0;
    seg[nseg].j0 = 0; seg[nseg].t0 = clip_t0; seg[nseg].rate = grate; nseg++;
    double tr = clip_t0, tp = 0.5, ts = 0.5, tsvc = 0.5 + rnd() * Tg, tstat = 0;
    // the car copy (spk.c)
    struct copy_clock c; copy_clock_init(&c);
    int primed = 0, live = 0, playing = 0, exact = 0; double due_next = 0, last_in = 0, fed_t = 0, idle_t = 0, last_rate = 0, last_rate_t = -1;
    for (;;) {
        double t = tr; if (tp < t) t = tp; if (ts < t) t = ts; if (tsvc < t) t = tsvc;
        if (t > seconds) break;
        if (t == tr) {   // the mixer takes a grain (at its tick, or all at once after a stall)
            if (tr >= clip_end) {   // the clip ends: the next starts back to back or after a gap (passthru still sees the
                poll(&g, t, gj);    // old one's last grains on its next pass)
                double gap = rnd() < 0.5 ? 0 : 0.1 + 0.2 * rnd();
                clip_t0 = t + gap; clip_end = clip_t0 + 20 + 40 * rnd(); grain = 0;
                assert(nseg < SEGS);
                seg[nseg].j0 = gj; seg[nseg].t0 = clip_t0; seg[nseg].rate = grate; nseg++;
                memset(&g, 0, sizeof g);
                tr = clip_t0; continue;
            }
            g.taken += PLAY_GRAIN; gj += PLAY_GRAIN; grain++;
            double nominal = clip_t0 + grain * PLAY_GRAIN / grate;
            if (rnd() < 0.01) tr_stall = nominal + 0.005 + 0.020 * rnd();   // a burst: the next few grains at once
            tr = nominal > tr_stall ? nominal : tr_stall;
        } else if (t == tp) {   // passthru reads the play position
            poll(&g, t, gj);
            double u = rnd(), gap = stalls && u < 0.0003 ? 0.040 + 0.110 * rnd() : u < 0.01 ? 0.012 + 0.028 * rnd() : 0.001 + 0.0003 * rnd();
            if (gap >= 0.040) r.big_gaps++;
            tp = t + gap;
        } else if (t == tsvc) {   // the service plays a grain on the controller's clock
            if (!playing && scount >= COPY_START) playing = 1;
            if (playing) {
                if (scount < COPY_GRAIN) r.dry++;
                if (scount) idle_t = t;
                else if (t - idle_t > 3) { playing = 0; }
                for (int k = 0; k < COPY_GRAIN && scount; k++, scount--, shead = (shead + 1) % RCAP) {
                    double src = sq[shead];
                    if (src != src || t < settle) continue;
                    double e = (t + k * Tg / COPY_GRAIN) - (truth(src) + D);
                    r.err_min = e < r.err_min ? e : r.err_min; r.err_max = e > r.err_max ? e : r.err_max;
                    if (fabs(e) > r.err_abs_max) r.err_abs_max = fabs(e);
                    r.frames++;
                }
            } else idle_t = t;
            tsvc = t + Tg;
        } else {   // the car copy's loop (spk.c)
            #define SEND(SRC, M) do { for (long q_ = 0; q_ < (M); q_++) { assert(scount < RCAP); sq[(shead + scount++) % RCAP] = (SRC); } copy_clock_sent(&c, t, (M)); } while (0)
            ts = t + 0.001 + (rnd() < 0.002 ? 0.005 + 0.015 * rnd() : 0.0002 * rnd());
            if (t - tstat >= 0.05) {
                tstat = t; double e;
                if (primed && live) copy_clock_stat(&c, t, (unsigned)scount, due_next, &e);
                if (last_rate_t >= 0 && t > last_rate_t) { double s = fabs(c.rate - last_rate) / (t - last_rate_t); if (s > r.slew_max) r.slew_max = s; }
                last_rate = c.rate; last_rate_t = t;
                if (t > settle) { r.rate_min = c.rate < r.rate_min ? c.rate : r.rate_min; r.rate_max = c.rate > r.rate_max ? c.rate : r.rate_max; r.rate_sum += c.rate; r.rate_n++; }
            }
            long have = twr - trd, n = have < COPY_IN ? have : COPY_IN;
            double due = n ? tq_due[trd % TCAP] : 0;
            for (long i = 1; i < n; i++) if (fabs(tq_due[(trd + i) % TCAP] - (due + i / 48000.0)) > 0.0005) { n = i; break; }
            if (n <= 0) {
                if (primed && t - last_in > 0.15) primed = 0;
                if (live && t - fed_t > 0.02 && scount < 600) { SEND(NAN, 720); live = 0; }   // fade_tail
                continue;
            }
            double j0 = tq_src[trd % TCAP];
            trd += n; fed_t = last_in = t;
            due += D;
            int jump = primed && fabs(due - due_next) > 0.002, moved = 0;
            double thr = !primed || exact || jump ? COPY_EXACT : COPY_HARD;
            for (int i = 0; i < 4 && n; i++, thr = COPY_EXACT) {
                long a = copy_clock_align(&c, t, due, thr);
                exact = a != 0;
                if (!a) break;
                if (!moved++) r.realigns++;
                if (live && !jump) { SEND(NAN, 720); live = 0; }   // fade_tail
                else if (a > 0) { SEND(NAN, a); live = 0; }        // silence
                else { long k = -a < n ? -a : n; n -= k; due += k / COPY_RATE; j0 += k; }
            }
            due_next = due + n / COPY_RATE;
            if (!n) continue;
            if (!primed) { primed = 1; c.started = 0; }
            static int16_t in[COPY_IN * 2], out[1024 * 2];
            double ph = c.started ? c.phase : 1.0, step = c.step;
            long m = copy_clock_pcm(&c, in, n, out);
            for (long k = 0; k < m; k++) { assert(scount < RCAP); sq[(shead + scount++) % RCAP] = j0 - 1 + ph + k * step; }
            copy_clock_sent(&c, t, m);
            live = 1;
        }
    }
    return r;
}

static void check(double spk_ppm, double game_ppm, double target_ms, double seconds, int clips, int stalls) {
    struct result r = run(spk_ppm, game_ppm, target_ms, seconds, clips, stalls, (unsigned)(spk_ppm * 7 + game_ppm * 13 + target_ms + seconds + stalls));
    double want = (game_ppm - spk_ppm) * 1e-6, mean = r.rate_sum / r.rate_n;   // the rate that makes the two clocks agree
    printf("%4.0f min, controller %+5.0f ppm, game %+3.0f ppm, target %3.0f ms%s%s: TV vs controller %+.2f..%+.2f ms over %.0f min of audio; "
           "rate %+.0f..%+.0f ppm (mean %+.0f, clocks %+.0f), fastest change %.0f ppm/s; %ld realigns, %ld dry grains, %ld stalls of 40..150 ms\n",
           seconds / 60, spk_ppm, game_ppm, target_ms, clips ? ", clips" : "", stalls ? ", stalls" : "", r.err_min * 1e3, r.err_max * 1e3,
           r.frames / 48000.0 / 60, r.rate_min * 1e6, r.rate_max * 1e6, mean * 1e6, want * 1e6, r.slew_max * 1e6, r.realigns, r.dry, r.big_gaps);
    assert(r.frames > (seconds - 70) * 48000 * 0.9);
    assert(r.err_abs_max < 0.005);                         // within ±5 ms of the TV after settling
    assert(r.slew_max <= COPY_SLEW * 1.0001);              // rate changes slew-limited (500 ppm/s): no audible pitch moves
    assert(r.rate_max <= COPY_RANGE && r.rate_min >= -COPY_RANGE);
    assert(fabs(mean - want) < 0.00015);                   // it follows the clocks' real difference
    if (!stalls) assert(r.rate_max - want < 0.0003 && want - r.rate_min < 0.0003);   // steady: within ±300 ppm of it
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    for (int stalls = 0; stalls < 2; stalls++) {
        check(+750, 0, 90, 1200, 0, stalls);
        check(-750, 0, 90, 1200, 0, stalls);
        check(+2500, 0, 90, 1200, 0, stalls);
        check(-2500, 0, 90, 1200, 0, stalls);
    }
    check(+750, +40, 90, 1800, 1, 1);
    check(-2500, -40, 90, 1800, 1, 1);
    check(+2500, +40, 250, 1800, 1, 1);
    check(+750, +20, 90, 8 * 3600, 1, 1);
    check(-750, -20, 90, 8 * 3600, 1, 1);
    printf("car copy: passed\n");
    return 0;
}
