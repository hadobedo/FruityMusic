// handover.c - offline test of src/radio/handover.h and src/spk/copy_fade.h: our station's sound moving to a new stream
// (radio-parked-3.log: the request let go, the next one found 60..150 ms later with nothing committed yet), getting
// out of the car (the game's "radio off, tuned 0" and the on-foot radio coming on), and the controller copy fading out.
// The game's rings are simulated the way passthru.c sees them: the decoder commits 40 ms chunks up to 120 ms ahead of
// play, the mixer takes 256-frame grains, passthru passes every millisecond and picks streams every 5 ms. Each ring
// frame carries what it is (our queue frame number, the copied station's own audio, silence), so what the game plays
// can be checked frame by frame: none of the copied station's audio, no silence of ours, no frame skipped or repeated
// across the handover. The old passthru (a stream taken at the 10 Hz pass, not filled, nothing given again, the next
// clip left alone) runs the same scenarios for comparison.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/radio/handover.h"
#include "../src/spk/copy_fade.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define RF     7680          // ring frames (30,720 B of stereo)
#define CHUNK  1920          // a commit: 40 ms
#define LEAD   5760          // the decoder commits up to 120 ms ahead of play
#define GRAIN  256
#define MS     48            // frames a millisecond
#define DONOR  (-1L)         // the copied station's own audio
#define SIL    (-2L)         // silence
#define NG     4             // game streams
#define NS     5             // our table: 4 requests, then RT (the one let go, followed while it plays out)
#define RTI    4
#define NEVER  (1L << 40)

static int16_t smp(long id) { return id == DONOR ? -7777 : id == SIL ? 0 : (int16_t)(5000 + id % 20000); }

typedef struct {
    int on, playing, ended;
    long rr, ww;                       // frames played / committed
    long id[RF]; int16_t s[RF];        // per ring frame: what it is, its left sample
    long t_appear, t_seen, t_commit, t_letgo, t_cut, t_gone, t_start;   // frames
    int primed, after;                 // primed: one chunk, never starts; after >= 0: starts when that one has ended
} gstream;

typedef struct { long t; int g; long id; int16_t s; } played_t;
static played_t out[48000 * 4];
static long nout;

typedef struct { int g, used, adopt, fresh; long lr, lw; uint64_t rt, wt; double t_adv; } ent;

typedef struct {
    int newer;                         // the new passthru (handover.h); 0: the old one
    gstream G[NG]; ent T[NS];
    struct handover hv; int primary; long rd;
    long t, end, letgo_seen[NG];
    uint64_t station, only;            // exit test: hv_station
    int exit_test, keep;
} sim;

static void g_commit(gstream *s, long n, long what) {
    for (long k = 0; k < n; k++) { long p = (s->ww + k) % RF; s->id[p] = what; s->s[p] = smp(what); }
    s->ww += n;
}
static void game_step(sim *m) {
    for (int i = 0; i < NG; i++) {
        gstream *s = &m->G[i];
        if (!s->on && m->t >= s->t_appear && m->t < s->t_gone && !s->ended) s->on = 1;
        if (s->on && m->t >= s->t_gone) s->on = 0;
        if (!s->on) continue;
        if (m->t >= s->t_commit && m->t < s->t_letgo) {
            if (s->primed) { if (!s->ww) g_commit(s, CHUNK, DONOR); }
            else while (s->ww - s->rr <= LEAD - CHUNK) g_commit(s, CHUNK, DONOR);
        }
        if (!s->playing && !s->ended && !s->primed && s->ww - s->rr >= GRAIN &&
            (s->after >= 0 ? m->G[s->after].ended : m->t >= s->t_start)) s->playing = 1;
        if (s->playing && m->t >= s->t_cut) { s->playing = 0; s->ended = 1; }
    }
}
// a mixer tick: each voice playing gives a grain (the last one of a finished stream may be short); a voice whose
// decoder is done and ring is dry ends, and one waiting on it starts in the same tick
static void game_grain(sim *m, long tg) {
    for (int i = 0; i < NG; i++) {
        gstream *s = &m->G[i];
        if (s->on && s->playing && s->ww == s->rr && m->t >= s->t_letgo) { s->playing = 0; s->ended = 1; }
    }
    for (int i = 0; i < NG; i++) {
        gstream *s = &m->G[i];
        if (s->on && !s->playing && !s->ended && s->after >= 0 && m->G[s->after].ended && s->ww - s->rr >= GRAIN) s->playing = 1;
    }
    for (int i = 0; i < NG; i++) {
        gstream *s = &m->G[i];
        if (!s->on || !s->playing) continue;
        long n = s->ww - s->rr;
        if (n < GRAIN && m->t < s->t_letgo) continue;   // (an underrun of the game's own: not in these runs)
        if (n > GRAIN) n = GRAIN;
        for (long k = 0; k < n; k++) { long p = (s->rr + k) % RF; out[nout++] = (played_t){ tg + k, i, s->id[p], s->s[p] }; }
        s->rr += n;
    }
}

// our side, as passthru.c
static void write_ring(gstream *s, long at, long n, const long *ids, const int16_t *ss) {
    for (long k = 0; k < n; k++) { long p = (at + k) % RF; s->id[p] = ids[k]; s->s[p] = ss[k]; }
}
static void feed(sim *m, int i, long at, long n, uint64_t at_b) {
    static long ids[RF]; static int16_t pcm[RF * 2], l[RF];
    long q0 = m->rd;
    for (long k = 0; k < n; k++) { ids[k] = q0 + k; pcm[2 * k] = pcm[2 * k + 1] = smp(q0 + k); }
    m->rd += n;
    if (m->newer && i == m->hv.cur.idx) { hv_fade(&m->hv, pcm, n, 2); hv_fed(&m->hv, i, at_b, (uint32_t)n * 4, q0, (uint32_t)n); }
    for (long k = 0; k < n; k++) l[k] = pcm[2 * k];
    write_ring(&m->G[m->T[i].g], at, n, ids, l);
}
static void silence(sim *m, int i, long at, long n) {
    static long ids[RF]; static int16_t l[RF];
    for (long k = 0; k < n; k++) { ids[k] = SIL; l[k] = 0; }
    write_ring(&m->G[m->T[i].g], at, n, ids, l);
}
static void drop(sim *m, int i) { m->T[i].used = 0; if (m->newer) hv_gone(&m->hv, i); }
static void resolve(sim *m) {
    double now = m->t / 48000.0;
    for (int i = 0; i < NS; i++) {   // a request let go (seen 5 ms later); a player gone
        ent *e = &m->T[i]; if (!e->used) continue;
        gstream *s = &m->G[e->g];
        if (!s->on) { drop(m, i); if (m->primary == i && !m->newer) m->primary = -1; continue; }
        if (i < RTI && m->t >= s->t_letgo + 5 * MS) {
            if (m->newer && i == m->primary) {   // retire()
                if (m->T[RTI].used) drop(m, RTI);
                if (m->hv.prev.idx == RTI) m->hv.prev.idx = -1;
                m->T[RTI] = *e; if (m->T[RTI].t_adv <= 0) m->T[RTI].t_adv = now;
                if (m->hv.cur.idx == i) m->hv.cur.idx = RTI;
                m->primary = RTI; e->used = 0;
            } else { drop(m, i); if (m->primary == i && !m->newer) m->primary = -1; }
        }
    }
    for (int k = 0; k < NG; k++) {   // found: its player and decoder are there
        gstream *s = &m->G[k];
        if (!s->on || m->t < s->t_seen || m->t >= s->t_letgo) continue;
        int in = 0; for (int i = 0; i < NS; i++) if (m->T[i].used && m->T[i].g == k) in = 1;
        if (in) continue;
        for (int i = 0; i < RTI; i++) if (!m->T[i].used) {
            m->T[i] = (ent){ k, 1, 0, 1, s->rr, s->ww, 0, (uint64_t)(s->ww - s->rr) * 4, 0 };
            break;
        }
    }
}
static void choose(sim *m) {
    double now = m->t / 48000.0;
    if (!m->newer) {   // the old 10 Hz pick: the first stereo stream of ours while the one fed is gone
        if (m->primary >= 0 && m->T[m->primary].used) return;
        m->primary = -1;
        for (int i = 0; i < RTI && m->primary < 0; i++) if (m->T[i].used && m->station == m->only) m->primary = i;
        return;
    }
    struct hv_cand c[NS]; memset(c, 0, sizeof c);
    for (int i = 0; i < NS; i++) if (m->T[i].used) c[i] = (struct hv_cand){ 1, m->station == m->only, 2, i == RTI, m->T[i].t_adv };
    int np = hv_pick(c, NS, m->primary, now);
    if (np == m->primary) return;
    if (np >= 0) {
        long expect = hv_q_end(&m->hv), rd = m->rd;
        long o = hv_take(&m->hv, np, np, 4, rd, now);
        long back = 0;
        if (o < rd && rd == expect) { back = rd - o; m->rd = o; }
        if (!back) m->hv.origin = rd;
        m->T[np].adopt = 1;
    }
    m->primary = np;
}
static void pass(sim *m) {
    double now = m->t / 48000.0;
    for (int i = 0; i < NS; i++) {
        ent *e = &m->T[i]; if (!e->used) continue;
        gstream *s = &m->G[e->g];
        long r = s->rr, w = s->ww, n = w - e->lw, passed = r - e->lr, queued = w - r;
        uint64_t played = e->rt + (uint64_t)passed * 4;
        if (passed) e->t_adv = now;
        if (m->newer) hv_seen(&m->hv, i, played, now);
        if (m->newer && i == RTI && now - e->t_adv > 0.3) { drop(m, i); continue; }
        int ours = m->station == m->only;
        if (i == m->primary && e->adopt && !queued) e->adopt = 0;
        int fill = m->newer && i == m->primary && e->adopt;
        int other = m->newer && ours && i != m->primary;
        if (e->fresh) { e->fresh = 0; if (other && !fill && queued) silence(m, i, r, queued); }
        if (fill) { e->adopt = 0; feed(m, i, r, queued, played); }
        else if (n) {
            if (i == m->primary && ours) feed(m, i, e->lw, n, e->wt);
            else if (other) silence(m, i, e->lw, n);
        }
        e->wt += (uint64_t)n * 4; e->lw = w; e->rt = played; e->lr = r;
    }
    if (m->newer && m->primary >= 0 && m->primary == m->hv.cur.idx) {
        long f = hv_recheck(&m->hv, now);
        if (f >= 0) {
            long expect = hv_q_end(&m->hv); int ok = m->rd == expect && f < m->rd;
            if (ok) m->rd = f;
            hv_refill(&m->hv, f, ok);
            if (ok) m->T[m->primary].adopt = 1;
        }
    }
}
// the exit: the player's radio as passthru reads it, 10 times a second
static void radio_read(sim *m) {
    long ms = m->t / MS; int on; uint64_t cur;
    if (ms < 1000) { on = 1; cur = m->only; }            // in the car, on ours
    else if (ms < 1400) { on = 0; cur = 0; }              // "radio off, tuned 0x0" as you get out
    else if (ms < 1700) { on = 1; cur = 0x2222; }         // the on-foot radio comes on with a game station
    else { on = 0; cur = 0; }                             // turned off (PK_A_FOOT_OFF)
    if (m->newer) m->station = hv_station(m->station, m->only, on, cur, m->keep);
    else { if (m->only && on && cur && cur != m->only) m->station = 0; if (on && cur == m->only) m->station = cur; }
}
static void run(sim *m) {
    nout = 0; m->rd = 1000; m->primary = -1; hv_init(&m->hv);
    for (m->t = 0; m->t < m->end; m->t += MS) {
        long g0 = (m->t + GRAIN - 1) / GRAIN * GRAIN;
        for (long tg = g0; tg < m->t + MS; tg += GRAIN) game_grain(m, tg);
        game_step(m);
        if (m->exit_test && m->t % (100 * MS) == 0) radio_read(m);
        if (m->t % (5 * MS) == 0) resolve(m);   // passthru's fast pass: resolve, then (new) pick at once
        if (m->newer ? m->t % (5 * MS) == 0 : m->t % (100 * MS) == 0) choose(m);
        pass(m);
    }
}

typedef struct { double donor_ms, sil_ms, skip_ms, rep_ms, gap_ms, game_gap_ms; int disc, faded; } result;
static result measure(const sim *m) {
    result r = {0};
    long prev = -1, first_t = -1, last_end = -1; int last_g = -1;
    {   // the game's gap: from the old stream's last frame to the next one's first, whatever they play
        long end0 = -1; int g0 = -1;
        for (long k = 0; k < nout; k++) {
            if (g0 >= 0 && out[k].g != g0 && end0 >= 0) { double gg = (out[k].t - end0) / (double)MS; if (gg > r.game_gap_ms) r.game_gap_ms = gg; }
            g0 = out[k].g; end0 = out[k].t + 1;
        }
    }
    for (long k = 0; k < nout; k++) {
        const played_t *p = &out[k];
        if (p->id >= 0 && first_t < 0) first_t = p->t;
        if (first_t < 0) continue;
        if (p->id == DONOR) { r.donor_ms += 1.0 / MS; continue; }
        if (p->id == SIL) { r.sil_ms += 1.0 / MS; continue; }
        if (p->g != last_g && last_g >= 0) {   // another stream takes over: the game's gap, the fade-in
            double gap = (p->t - last_end) / (double)MS; if (gap > r.gap_ms) r.gap_ms = gap;
            if (m->newer) {
                int ok = abs(p->s) <= abs(smp(p->id)) / 10 + 1;
                for (int j = 1; j < HV_FADE && k + j < nout; j++) if (abs(out[k + j].s) < abs(out[k + j - 1].s) - 40) ok = 0;
                if (k + HV_FADE < nout && out[k + HV_FADE].s != smp(out[k + HV_FADE].id)) ok = 0;
                r.faded += ok;
            }
        }
        if (prev >= 0 && p->id != prev + 1) { r.disc++; if (p->id > prev + 1) r.skip_ms += (p->id - prev - 1.0) / MS; else r.rep_ms += (prev + 1.0 - p->id) / MS; }
        prev = p->id; last_g = p->g; last_end = p->t + 1;
    }
    return r;
}
static void print(const char *who, result r) {
    printf("    %-4s copied station's audio %5.1f ms, silence %5.1f ms, skipped %5.1f ms, repeated %5.1f ms, jumps %d; music gap %5.1f ms (the game's %5.1f)\n",
           who, r.donor_ms, r.sil_ms, r.skip_ms, r.rep_ms, r.disc, r.gap_ms, r.game_gap_ms);
}

static void base(sim *m, int newer) {
    memset(m, 0, sizeof *m);
    m->newer = newer; m->only = m->station = 0x1111; m->end = 1500 * MS;
    for (int i = 0; i < NG; i++) m->G[i] = (gstream){ .t_appear = NEVER, .t_seen = NEVER, .t_commit = NEVER, .t_letgo = NEVER,
                                                    .t_cut = NEVER, .t_gone = NEVER, .t_start = NEVER, .after = -1 };
    gstream *a = &m->G[0];   // A: the stream playing ours, from the start
    a->t_appear = 0; a->t_seen = 0; a->t_commit = 0; a->t_start = 0;
}
// scenario: kind, the resolve delay (ms), the game's other timings
enum { PLAYS_OUT, CUT_GONE, CUT_STAYS, TWO_FOUND, COMMITTED_FIRST };
static const char *kname[] = {
    "old one plays out, next starts as it runs dry",
    "old one cut and gone, next requested 50 ms later (radio-parked-3)",
    "old one cut, still listed (stops moving)",
    "two found at once, the primed next clip first",
    "next committed before we find it",
};
static void scenario(sim *m, int newer, int kind, int delay) {
    base(m, newer);
    long t0 = 600 * MS;
    gstream *a = &m->G[0], *b = &m->G[2], *c = &m->G[1];
    a->t_letgo = t0;
    if (kind == CUT_GONE || kind == TWO_FOUND) { a->t_cut = t0 + 2 * MS; a->t_gone = t0 + 4 * MS; }
    if (kind == CUT_STAYS) { a->t_cut = t0 + 2 * MS; a->t_gone = t0 + 500 * MS; }
    long app = kind == PLAYS_OUT || kind == COMMITTED_FIRST ? t0 + 10 * MS : t0 + 50 * MS;
    b->t_appear = app; b->t_seen = app + delay * MS;
    b->t_commit = kind == COMMITTED_FIRST ? b->t_seen - 30 * MS : b->t_seen + 2 * MS;
    if (b->t_commit < app) b->t_commit = app;
    if (kind == PLAYS_OUT || kind == COMMITTED_FIRST) b->after = 0;
    else b->t_start = b->t_commit + 64 * MS;
    if (kind == TWO_FOUND) { c->t_appear = app; c->t_seen = b->t_seen - 5 * MS; c->t_commit = c->t_seen + 1 * MS; c->primed = 1; }
}

static void handovers(void) {
    static const int delays[] = { 60, 62, 90, 120, 136, 149, 150 };
    printf("handover: our station's sound moves to a new stream (frames as the game plays them, after ours first plays)\n");
    for (int kind = 0; kind < 5; kind++) {
        printf("  %s\n", kname[kind]);
        for (unsigned d = 0; d < sizeof delays / sizeof *delays; d++) {
            static sim m;
            scenario(&m, 0, kind, delays[d]); run(&m); result o = measure(&m);
            scenario(&m, 1, kind, delays[d]); run(&m); result r = measure(&m);
            printf("   found %3d ms after it appeared:\n", delays[d]);
            print("old", o); print("new", r);
            // (what the game played of a stream before we found it can't be helped: only a stream committed before
            // it is found, and found after it started)
            double before = 0;
            for (long k = 0; k < nout; k++) if (out[k].g == 2 && out[k].t < m.G[2].t_seen) before += 1.0 / MS;
            // (+ up to one fast pass and a grain: passthru looks for new streams every 5 ms)
            CHECK(r.donor_ms <= (before > 0 ? before + 5.0 + 5.4 : 0.01), "%s, %d ms: %.1f ms of the copied station's audio (%.1f before it was found)", kname[kind], delays[d], r.donor_ms, before);
            CHECK(r.skip_ms == 0 && r.rep_ms == 0 && r.disc == 0, "%s, %d ms: not sample-continuous (%d jumps)", kname[kind], delays[d], r.disc);
            // the primed clip found first: the one that plays is taken within a pick (5 ms) of its first grain
            CHECK(r.sil_ms <= (kind == TWO_FOUND ? 11 : 0), "%s, %d ms: %.1f ms of silence", kname[kind], delays[d], r.sil_ms);
            CHECK(r.faded == 1, "%s, %d ms: the new stream doesn't fade in", kname[kind], delays[d]);
            // the music's gap is the game's own (no stream to play in), plus the primed clip's pick
            CHECK(r.gap_ms <= r.game_gap_ms + r.donor_ms + (kind == TWO_FOUND ? 11 : 0) + 0.01, "%s, %d ms: a gap of %.1f ms (the game's %.1f)", kname[kind], delays[d], r.gap_ms, r.game_gap_ms);
        }
    }
}

// getting out: the parked car's stream (A) plays on; the radio reads off / tuned 0, then the on-foot radio on another
// station, then off. keep (pt_keep): the car's stream stays ours throughout
static void exit_ring(void) {
    printf("exit: the parked car's stream through \"radio off, tuned 0\" and the on-foot radio coming on\n");
    for (int pass_ = 0; pass_ < 3; pass_++) {
        static sim m; base(&m, pass_ > 0); m.exit_test = 1; m.keep = pass_ == 2; m.end = 3000 * MS;
        run(&m); result r = measure(&m);
        print(pass_ == 0 ? "old" : pass_ == 1 ? "new, no keep" : "new", r);
        if (pass_ == 2) {
            CHECK(r.donor_ms == 0 && r.sil_ms == 0 && r.disc == 0 && r.gap_ms == 0, "the ring wasn't fed straight through the exit");
            CHECK(m.station == m.only && m.primary == 0, "the parked car's stream isn't ours any more");
        } else CHECK(r.donor_ms > 0, "without keep the on-foot radio on another station should have dropped the car's stream");
    }
}

// the controller copy as you get out: spk.c's loop in 1000-frame blocks of a full-level tone. want: the mode spk.c
// works out (2 car copy, 0 game radio only), can: our stream still fed
static void fade(void) {
    printf("controller copy: getting out of the car (radio off for a moment, then on foot), back in during the fade\n");
    static int16_t blk[1000 * 2];
    for (int kind = 0; kind < 3; kind++) {
        struct copy_fade f; copy_fade_init(&f);
        int last = 2; long frames = 0, fade_frames = 0, mode0_at = -1; double maxstep = 0, prev = 1, minlvl = 1, endlvl = -1;
        for (long b = 0; b < 2000; b++) {
            long ms = frames / MS; int want;
            if (kind == 0) want = ms < 1000 ? 2 : 0;                       // out (the radio's off flicker reads as out too)
            else if (kind == 1) want = ms < 1000 || ms >= 1200 ? 2 : 0;    // out, back in after 200 ms
            else want = ms < 1000 || ms >= 1006 ? 2 : 0;                   // the radio off for 6 ms in the car
            int mode = copy_fade_mode(&f, last, want, 1);
            if (mode != 2) { if (mode0_at < 0) mode0_at = frames; last = mode; frames += 1000; continue; }
            for (int i = 0; i < 1000; i++) blk[2 * i] = blk[2 * i + 1] = 30000;
            copy_fade_apply(&f, blk, 1000);
            for (int i = 0; i < 1000; i++) {
                double lv = blk[2 * i] / 30000.0, st = fabs(lv - prev);
                if (st > maxstep) maxstep = st;
                if (lv < minlvl) minlvl = lv;
                if (lv < 1) fade_frames++;
                prev = lv;
            }
            endlvl = prev; last = mode; frames += 1000;
        }
        if (kind == 0) {
            printf("  out: fades over %.0f ms (before: a 15 ms ramp), largest step %.5f of full level, car copy stops %.0f ms after getting out\n",
                   fade_frames / 48.0, maxstep, (mode0_at - 1000.0 * MS) / MS);
            CHECK(fade_frames >= COPY_FADE_OUT - 1000 && fade_frames <= COPY_FADE_OUT + 1000, "fade length %ld frames", fade_frames);
            CHECK(maxstep < 3.0 / COPY_FADE_OUT, "a step of %.5f in the fade", maxstep);
            CHECK(mode0_at >= 0 && mode0_at - 1000 * MS <= COPY_FADE_OUT + 1000 && minlvl < 0.001, "the copy didn't end silent");
        } else if (kind == 1) {
            printf("  back in after 200 ms: lowest level %.2f, back to %.2f, largest step %.5f\n", minlvl, endlvl, maxstep);
            CHECK(mode0_at < 0 && endlvl == 1 && minlvl > 0.2 && minlvl < 0.8 && maxstep < 3.0 / COPY_FADE_OUT, "back in: not a smooth dip");
        } else {
            printf("  radio off for 6 ms in the car: lowest level %.4f\n", minlvl);
            CHECK(mode0_at < 0 && minlvl > 0.99, "a 6 ms off in the car dips to %.4f", minlvl);
        }
    }
}

int main(void) {
    handovers();
    exit_ring();
    fade();
    // the bookkeeping on its own: a frame played maps back to the queue (silence after a short commit too)
    struct handover h; hv_init(&h);
    hv_take(&h, 0, 0, 4, 100, 0);
    hv_fed(&h, 0, 0, 4000, 100, 1000);
    hv_fed(&h, 0, 4000, 4000, 1100, 500);       // an underrun: 500 frames then silence
    CHECK(hv_frame_at(&h.cur, 0) == 100 && hv_frame_at(&h.cur, 2000) == 600 && hv_frame_at(&h.cur, 4000) == 1100, "frame_at");
    CHECK(hv_frame_at(&h.cur, 6800) == 1600 && hv_frame_at(&h.cur, 9000) == 1600, "frame_at past the end");
    hv_fed(&h, 0, 2000, 1000, 600, 250);        // filled again from 2000: what came after is forgotten
    CHECK(hv_frame_at(&h.cur, 2000) == 600 && hv_frame_at(&h.cur, 3000) == 850 && hv_q_end(&h) == 850, "frame_at after a fill");
    if (fails) { printf("handover: %d FAILED\n", fails); return 1; }
    printf("handover: passed\n");
    return 0;
}
