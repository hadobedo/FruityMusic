// HD Haptics (see haptics.h). Copyright (C) 2026 hadobedo. GPL-3.0-or-later.
//
// Timing, as in experiments/haptics/service_hap.c: the generator runs on the PCM as it is handed over, and its output
// runs HWAVE_DELAY (30 ms) behind its input so a thump lands where its kick started. So output sample j belongs to
// input frame j - HWAVE_DELAY, and is due when that frame is heard: the chunk's own due time (now + the path's lead for
// library audio; a game station's audio has already played) plus its place in the chunk. The writer asks for the
// samples due when each ring slot reaches the actuators: now + what is queued ahead of it in the ring + the output's
// own latency (HAP_OUT_LAT, a guess), less the TV's delay. The controller speaker in the car (haptics_padspk) rides in
// the same ring slots, so it and the haptics leave the game in the same pass. Each has its own reader in the queue: the
// speaker's waits for the TV, the haptics' also haptics_sync_ms later (> 0) and haptics_feel ms earlier. A setting
// changed mid-song moves its reader at once (a short fade from where it was), not one sample a grain.
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "haptics.h"
#include "hwave.h"

#define HQ          32768     // timed queue: 680 ms (the foot lead is 250 ms)
#define HAP_OUT_LAT 0.010     // from the game's submit to the actuators (unmeasured)

static haptics_log_fn g_log;
static atomic_int g_on, g_strength = 60, g_active, g_lead[2] = { 150, 250 }, g_sync, g_tvdelay;
static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
static float g_qv[HQ], g_qs[HQ]; static double g_qd[HQ]; static long g_qw, g_qlo;   // under g_m (g_qs: the speaker's sample;
                                                                                     // g_qlo: the oldest still this stream's)
// A reader in the queue (under g_m): where it is, locked on (in order, nudged a sample at a time) and how far off (s),
// the offset it was last asked for (s: a change moves it at once) and the fade from where it was
#define XF 256
typedef struct { long r; int lock; double err, off; int have_off; long xr; int xn; } reader;
static reader g_hr, g_sr;   // the haptics', the speaker's
static float g_sdl[HWAVE_DELAY]; static int g_sdi;   // the speaker's delay line: its sample j is input j - HWAVE_DELAY, as the haptics' (under g_m)
static atomic_int g_spk; static atomic_uint g_spkgain = 0x3F800000u;   // the controller speaker through the game (haptics_padspk)
static atomic_long g_spk_fed;
static double g_next_due[4];   // where each path's last chunk ended (under g_m): the next one carries on from there
#define FEEL_MAX 80
static atomic_int g_feel = 20;   // ms the haptics come ahead of the sound (touch is felt a little later than it's heard)
static atomic_long g_spk_slips;
static hwave G; static int G_init;                                     // under g_m
static atomic_long g_fed, g_dropped, g_written, g_ours, g_pumps, g_resyncs;
static atomic_int g_peak_q;   // our largest sample written, x10000 (stats)
// Vehicle only: the mode, the writer's target gain (float bits) and where it is now (the writer thread's own), and the
// last reading (main thread: haptics_tick sets them, haptics_stats shows them)
static atomic_int g_vehicle;
static atomic_uint g_vtarget = 0x3F800000u;   // 1.0f
static float g_vcur = 1;
static hap_vsense g_vs; static float g_vg = 1;

static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

// The recorder ("haptics rec N", for demo videos): what went to the actuators, after the vehicle gain, and where the
// player was. The writer thread only copies into two rings; the main thread (haptics_tick) writes them to the file.
// File: "HAPREC1\0", then records: 'W' double due, u32 n, float gain, int16 v[n] (v / 32767 = the sample sent) and
// 'V' double t, i32 in_car, float dist, fade, duck, gain (20 a second, vehicle only on); "T" double mono, double real
// (both clocks, once at the start: lines it up with a phone's video)
#define REC_SN (1 << 20)
#define REC_BN 4096
typedef struct { double t; uint32_t at, n; float gain; } rec_blk;
static int16_t *g_rs; static rec_blk g_rb[REC_BN];
static atomic_long g_rs_w, g_rb_w; static long g_rs_r, g_rb_r;
static atomic_int g_rec_on; static double g_rec_until; static FILE *g_rec_f; static long g_rec_lost;
static char g_rec_name[96];
static void rec_put(double due, const float *v, int n, float gain) {   // (writer thread)
    if (!atomic_load(&g_rec_on)) return;
    long sw = atomic_load(&g_rs_w), bw = atomic_load(&g_rb_w);
    if (sw - g_rs_r + n > REC_SN || bw - g_rb_r >= REC_BN) { g_rec_lost++; return; }
    for (int k = 0; k < n; k++) { float x = v[k] * 32767; g_rs[(sw + k) % REC_SN] = (int16_t)(x > 32767 ? 32767 : x < -32767 ? -32767 : x); }
    g_rb[bw % REC_BN] = (rec_blk){ due, (uint32_t)(sw % REC_SN), (uint32_t)n, gain };
    atomic_store(&g_rs_w, sw + n); atomic_store(&g_rb_w, bw + 1);
}
static void rec_drain(void) {   // (main thread)
    double now = now_s();
    if (!g_rec_f) return;
    long bw = atomic_load(&g_rb_w);
    for (; g_rb_r < bw; g_rb_r++) {
        rec_blk b = g_rb[g_rb_r % REC_BN];
        fputc('W', g_rec_f); fwrite(&b.t, 8, 1, g_rec_f); fwrite(&b.n, 4, 1, g_rec_f); fwrite(&b.gain, 4, 1, g_rec_f);
        uint32_t first = b.n < REC_SN - b.at ? b.n : REC_SN - b.at;
        fwrite(g_rs + b.at, 2, first, g_rec_f); if (b.n > first) fwrite(g_rs, 2, b.n - first, g_rec_f);
        g_rs_r += b.n;
    }
    if (now >= g_rec_until) {
        atomic_store(&g_rec_on, 0);
        long left = atomic_load(&g_rb_w) - g_rb_r; (void)left;
        fclose(g_rec_f); g_rec_f = NULL;
        if (g_log) g_log("haptics: recording %s done (%ld blocks didn't fit)", g_rec_name, g_rec_lost);
    }
}
static void rec_vsense(double t, const hap_vsense *s, float g) {
    if (!g_rec_f) return;
    int32_t c = s->in_car; float f[4] = { s->dist, s->fade, s->duck, g };
    fputc('V', g_rec_f); fwrite(&t, 8, 1, g_rec_f); fwrite(&c, 4, 1, g_rec_f); fwrite(f, 4, 4, g_rec_f);
}
int haptics_rec(int secs, const char *dir, char *out, int n) {   // (main thread) 0: stop now
    if (secs <= 0) { if (g_rec_f) g_rec_until = 0; snprintf(out, n, "rec stopping"); return 0; }
    if (g_rec_f) { snprintf(out, n, "rec already on: %s, %.0f s left", g_rec_name, g_rec_until - now_s()); return -1; }
    if (!g_rs && !(g_rs = malloc(REC_SN * sizeof *g_rs))) { snprintf(out, n, "rec: no memory"); return -1; }
    for (int i = 1; i < 1000; i++) {
        snprintf(g_rec_name, sizeof g_rec_name, "%s/haprec%d.bin", dir, i);
        if (access(g_rec_name, F_OK)) break;
    }
    if (!(g_rec_f = fopen(g_rec_name, "wb"))) { snprintf(out, n, "rec: can't write %s", g_rec_name); return -1; }
    struct timespec r; clock_gettime(CLOCK_REALTIME, &r);
    double mono = now_s(), real = r.tv_sec + r.tv_nsec / 1e9;
    fwrite("HAPREC1", 8, 1, g_rec_f); fputc('T', g_rec_f); fwrite(&mono, 8, 1, g_rec_f); fwrite(&real, 8, 1, g_rec_f);
    g_rs_r = atomic_load(&g_rs_w); g_rb_r = atomic_load(&g_rb_w); g_rec_lost = 0;
    g_rec_until = mono + secs;
    atomic_store(&g_rec_on, 1);
    if (g_log) g_log("haptics: recording %d s to %s", secs, g_rec_name);
    snprintf(out, n, "rec %d s to %s", secs, g_rec_name);
    return 0;
}

static hwave_cfg cfg_now(void) {
    hwave_cfg c = hwave_defaults();
    c.enabled = 1;
    c.cap = HWAVE_CAP_MAX * atomic_load(&g_strength) / 100.0f;   // 60 % = the default cap (0.3), felt and liked over USB
    return c;
}

static void rd_reset(reader *q) { q->r = g_qw; q->lock = 0; q->xn = 0; }
static void reset_locked(void) { rd_reset(&g_hr); rd_reset(&g_sr); g_qlo = g_qw; }
void haptics_reset_queue(void) { pthread_mutex_lock(&g_m); reset_locked(); pthread_mutex_unlock(&g_m); }
void haptics_flush(void) {
    pthread_mutex_lock(&g_m);
    reset_locked(); memset(g_sdl, 0, sizeof g_sdl); memset(g_next_due, 0, sizeof g_next_due);
    if (G_init) hwave_reset(&G);
    pthread_mutex_unlock(&g_m);
}
void haptics_set(int on, int strength) {
    strength = strength < 1 ? 1 : strength > 100 ? 100 : strength;
    int was = atomic_exchange(&g_on, on != 0);
    atomic_store(&g_strength, strength);
    pthread_mutex_lock(&g_m);
    if (G_init) { hwave_cfg c = cfg_now(); hwave_set(&G, &c); }   // (already on: the new cap at once, no reset)
    pthread_mutex_unlock(&g_m);
    if (was != (on != 0)) haptics_flush();
}
void haptics_padspk(int on) { if (atomic_exchange(&g_spk, on != 0) != (on != 0)) haptics_flush(); }
void haptics_padspk_gain(float gain) { uint32_t b; memcpy(&b, &gain, 4); atomic_store(&g_spkgain, b); }
int haptics_padspk_on(void) { return atomic_load(&g_spk); }
void haptics_lead(int car_ms, int foot_ms) { atomic_store(&g_lead[0], car_ms); atomic_store(&g_lead[1], foot_ms); }
void haptics_feel(int ms) { atomic_store(&g_feel, ms < 0 ? 0 : ms > FEEL_MAX ? FEEL_MAX : ms); }
int haptics_feel_ms(void) { return atomic_load(&g_feel); }
void haptics_sync(int ms) { atomic_store(&g_sync, ms < -500 ? -500 : ms > 500 ? 500 : ms); }
// The TV plays the game's sound this much after the game outputs it (the speaker settings' controller delay, sync_ms):
// the actuators wait for it too, so a kick lands when you hear it, not when the game sends it
void haptics_tv_delay(int ms) { atomic_store(&g_tvdelay, ms < 0 ? 0 : ms > 400 ? 400 : ms); }
void haptics_vehicle(int on) {   // (on: the gain follows from the next haptics_tick; off: everywhere again, ramped up)
    atomic_store(&g_vehicle, on != 0);
    if (!on) haptics_vgain_set(1);
}
int haptics_vehicle_on(void) { return atomic_load(&g_vehicle); }
void haptics_vgain_set(float target) {
    target = target == target ? (target < 0 ? 0 : target > 1 ? 1 : target) : 0;
    uint32_t b; memcpy(&b, &target, 4); atomic_store(&g_vtarget, b);
}
static float vtarget(void) { uint32_t b = atomic_load(&g_vtarget); float f; memcpy(&f, &b, 4); return f; }

float haptics_vgain(const hap_vsense *s) {
    float g;
    if (s->in_car) g = 1;
    else if (!(s->dist >= 0) || s->dist >= HAP_V_FAR) return 0;   // (no vehicle radio, or out of range; NaN too)
    else {
        g = s->dist <= HAP_V_NEAR ? 1 : HAP_V_NEAR / s->dist;
        if (s->dist > HAP_V_FADE) { float x = (HAP_V_FAR - s->dist) / (HAP_V_FAR - HAP_V_FADE); g *= x * x * (3 - 2 * x); }
    }
    float f = s->fade == s->fade ? (s->fade < 0 ? 0 : s->fade > 1 ? 1 : s->fade) : 1;
    float d = s->duck >= 0 ? (s->duck > 1 ? 1 : s->duck) : 1;   // (unknown or NaN: the game's level left out)
    return g * f * d;
}
float haptics_ramp(float cur, float target, float *v, int n) {
    const float step = (float)(1.0 / (HAP_V_RAMP * HAP_RATE));
    for (int k = 0; k < n; k++) {
        if (cur < target) { cur += step; if (cur > target) cur = target; }
        else if (cur > target) { cur -= step; if (cur < target) cur = target; }
        v[k] *= cur;   // (gain 1: the sample exactly as it was)
    }
    return cur;
}

void haptics_active(int source) { if (atomic_exchange(&g_active, source) != source) haptics_flush(); }
int haptics_on(void) { return atomic_load(&g_on); }
int haptics_station(void) { return atomic_load(&g_on) && atomic_load(&g_active) == HAPTICS_STATION; }

static void push_locked(const float *v, const float *sp, double due0, long n) {
    for (long i = 0; i < n; i++) {
        long w = g_qw;
        if (w - g_hr.r >= HQ) { g_hr.r = w - HQ + 1; g_hr.xn = 0; atomic_fetch_add(&g_dropped, 1); }   // (nobody takes them: the oldest go)
        if (w - g_sr.r >= HQ) { g_sr.r = w - HQ + 1; g_sr.xn = 0; }
        if (w - g_qlo >= HQ) g_qlo = w - HQ + 1;
        g_qv[w % HQ] = v ? v[i] : 0; g_qs[w % HQ] = sp ? sp[i] : 0; g_qd[w % HQ] = due0 + i / (double)HAP_RATE;
        g_qw = w + 1;
    }
}
void haptics_push(const float *v, double due0, long n) { pthread_mutex_lock(&g_m); push_locked(v, NULL, due0, n); pthread_mutex_unlock(&g_m); }

void haptics_feed(int path, const int16_t *pcm, long frames) { haptics_feed_at(path, pcm, frames, now_s()); }
void haptics_feed_at(int path, const int16_t *pcm, long frames, double when) {
    // the speaker: the car's paths only (0 / 3, your music in the car stream); on foot the speaker service plays it
    int hap = atomic_load(&g_on), spk = atomic_load(&g_spk) && (path == 0 || path == 3);
    if ((!hap && !spk) || frames <= 0 || path < 0 || path > 3) return;
    double t0 = when + (path == 3 ? 0 : path == 2 ? -frames / (double)HAP_RATE : atomic_load(&g_lead[path]) / 1000.0);
    pthread_mutex_lock(&g_m);
    if (atomic_load(&g_active) != (path == 2 ? HAPTICS_STATION : HAPTICS_LIBRARY)) { pthread_mutex_unlock(&g_m); return; }
    // the same stream going on: its samples carry on from the last chunk's (the time this chunk came is a few ms off
    // either way: taken as it is, the gaps and overlaps between chunks were dropped or filled samples, a crackle)
    if (g_next_due[path] && fabs(t0 - g_next_due[path]) < 0.015) t0 = g_next_due[path];
    g_next_due[path] = t0 + frames / (double)HAP_RATE;
    if (hap && !G_init) { hwave_cfg c = cfg_now(); hwave_init(&G, &c); G_init = 1; }
    static float out[512 * 2], mono[512], sp[512];
    for (long i = 0; i < frames; ) {
        long k = frames - i < 512 ? frames - i : 512;
        if (hap) { hwave_process(&G, pcm + 2 * i, out, k); for (long j = 0; j < k; j++) mono[j] = out[2 * j]; }
        if (spk) for (long j = 0; j < k; j++) {   // (mono, through the delay line: lands with the haptics made from it)
            float x = (pcm[2 * (i + j)] + pcm[2 * (i + j) + 1]) / 65536.0f;
            sp[j] = g_sdl[g_sdi]; g_sdl[g_sdi] = x; g_sdi = (g_sdi + 1) % HWAVE_DELAY;
        }
        push_locked(hap ? mono : NULL, spk ? sp : NULL, t0 + (i - HWAVE_DELAY) / (double)HAP_RATE, k);   // (output j is input j - HWAVE_DELAY's)
        i += k;
    }
    if (spk) atomic_fetch_add(&g_spk_fed, frames);
    atomic_fetch_add(&g_fed, frames);
    pthread_mutex_unlock(&g_m);
}

// A setting moved this reader's offset (s, as subtracted from the slots' time): it goes there at once, not a sample a
// grain (that took seconds, and an earlier one never came: in order, late samples aren't dropped). It fades over XF
// samples from where it was. Later (off up): back in the queue, what's still this stream's. Earlier: ahead, what's
// queued; past that it's placed by time again.
static void rd_offset(reader *q, double off) {
    if (q->have_off && off != q->off && q->lock) {
        long d = lround((off - q->off) * HAP_RATE), to = q->r - d;
        long lo = g_qlo > g_qw - HQ + 1 ? g_qlo : g_qw - HQ + 1;
        if (to < lo) to = lo;   // (not that much kept: as far back as there is, the lock's nudges do the rest)
        if (to >= g_qw) q->lock = 0;
        else { q->xr = q->r; q->xn = XF; q->r = to; }
    }
    q->off = off; q->have_off = 1;
}
static int take2(reader *q, const float *src, double t_first, float *out, int n, int cont) {
    int ours = 0;
    pthread_mutex_lock(&g_m);
    if (cont && q->lock && q->r < g_qw) {   // locked on: the samples in order, the timing kept by one sample at a time
        double e = g_qd[q->r % HQ] - t_first;   // (> 0: the queue's next sample is for later than these slots)
        if (fabs(e) < 0.040) {
            q->err += (e - q->err) * 0.05;          // (each look is off by up to a grain: the game takes 256 at a time)
            int slip = q->err > 0.0015 ? 1 : q->err < -0.0015 ? -1 : 0;
            if (slip) { atomic_fetch_add(&g_spk_slips, 1); q->err -= slip / (double)HAP_RATE; }
            if (slip < 0 && q->r + 1 < g_qw) { q->r++; if (q == &g_hr) atomic_fetch_add(&g_dropped, 1); }   // late: one sample skipped
            for (int k = 0; k < n; k++) {
                float v;
                if (slip > 0 && k == n / 2) v = k ? out[k - 1] : 0;   // early: one held
                else if (q->r >= g_qw) { v = 0; q->lock = 0; }
                else { v = src[q->r % HQ]; q->r++; ours++; }
                if (q->xn > 0) {   // a setting moved it: from where it was to where it is now, over XF samples
                    float old = q->xr < g_qw ? src[q->xr % HQ] : 0, a = (float)(XF - q->xn + 1) / (XF + 1);
                    v = old + (v - old) * a; q->xr++; q->xn--;
                }
                out[k] = v;
            }
            pthread_mutex_unlock(&g_m);
            return ours;
        }
        q->lock = 0;   // too far off (a seek, a stall): placed by time again
    }
    q->xn = 0;
    int last = 0;
    for (int k = 0; k < n; k++) {
        double t = t_first + k / (double)HAP_RATE;
        while (q->r < g_qw && g_qd[q->r % HQ] < t - HAP_LATE) { q->r++; if (q == &g_hr) atomic_fetch_add(&g_dropped, 1); }   // too late now
        if (q->r < g_qw && g_qd[q->r % HQ] <= t + HAP_EARLY + 0.25 / HAP_RATE) { out[k] = src[q->r % HQ]; q->r++; ours++; last = 1; }
        else { out[k] = 0; last = 0; }   // nothing due yet (or nothing at all)
    }
    if (cont && last && q->r < g_qw) { q->lock = 1; q->err = 0; }   // the stream going on at the end: in order from here
    pthread_mutex_unlock(&g_m);
    return ours;
}
static int take_at(reader *q, const float *src, double off, double t_slots, float *out, int n) {
    pthread_mutex_lock(&g_m); rd_offset(q, off); pthread_mutex_unlock(&g_m);
    return take2(q, src, t_slots - off, out, n, 1);
}
static void rd_idle(reader *q) { pthread_mutex_lock(&g_m); rd_reset(q); pthread_mutex_unlock(&g_m); }
int haptics_take(double t_first, float *out, int n) { return take2(&g_hr, g_qv, t_first, out, n, 0); }

int haptics_pump(double now) {
    if (!game_haptics_ring()) return -1;
    hap_hdr h;
    if (game_haptics_io(0, &h, sizeof h, 0)) return -1;
    atomic_fetch_add(&g_pumps, 1);
    // what the cave mixes: the haptics (HD Haptics on, a source playing) and / or the controller speaker (haptics_padspk)
    uint32_t won = atomic_load(&g_on) && atomic_load(&g_active) ? HAP_MAGIC : 0;
    uint32_t wspk = atomic_load(&g_spk) && atomic_load(&g_active) == HAPTICS_LIBRARY ? HAP_SPK_MAGIC : 0;
    if (!won && !wspk) {   // not wanted: the game's grains go out untouched
        uint32_t z = 0;
        if (h.on == HAP_MAGIC) game_haptics_io(0, &z, 4, 1);
        if (h.spk_on == HAP_SPK_MAGIC) game_haptics_io(0x34, &z, 4, 1);
        return 0;
    }
    uint32_t avail = h.wpos - h.rpos;
    int was_on = h.on == HAP_MAGIC || h.spk_on == HAP_SPK_MAGIC;
    if (!was_on || avail > HAP_RING_N) {   // off, or stale (an earlier run's, or we fell behind): start at the cave's
        h.wpos = h.rpos; avail = 0;        // read position, then turn it on
        if (game_haptics_io(4, &h.wpos, 4, 1)) return -1;
        if (was_on) atomic_fetch_add(&g_resyncs, 1);
    }
    if (h.on != won && game_haptics_io(0, &won, 4, 1)) return -1;
    if (h.spk_on != wspk && game_haptics_io(0x34, &wspk, 4, 1)) return -1;
    if (avail >= HAP_TARGET) return 0;
    int n = HAP_TARGET - (int)avail;
    float buf[HAP_TARGET], sp[HAP_TARGET];
    // the slots go out now + what is queued ahead of them: they get the samples due then, less the TV's delay (the
    // controller waits for the TV). The speaker's samples ride in the same slots, read where they're due with the TV;
    // the haptics' haptics_sync later (> 0) and haptics_feel earlier (touch is felt a little after it's heard).
    double t_slots = now + avail / (double)HAP_RATE + HAP_OUT_LAT, tv = atomic_load(&g_tvdelay) / 1000.0;
    double hoff = tv + (atomic_load(&g_sync) - atomic_load(&g_feel)) / 1000.0;
    int ours = 0, pk = 0;
    if (won) ours = take_at(&g_hr, g_qv, hoff, t_slots, buf, n);
    else { rd_idle(&g_hr); memset(buf, 0, n * sizeof *buf); }
    if (wspk) { int o = take_at(&g_sr, g_qs, tv, t_slots, sp, n); if (!won) ours = o; }
    else rd_idle(&g_sr);
    if (wspk) {   // the speaker: its level, kept to -1..1 (a bad sample must never reach the game's mix)
        uint32_t gb = atomic_load(&g_spkgain); float g; memcpy(&g, &gb, 4);
        for (int k = 0; k < n; k++) { float v = sp[k] * g; sp[k] = v == v ? (v > 1 ? 1 : v < -1 ? -1 : v) : 0; }
        uint32_t at = h.wpos % HAP_RING_N, first = (uint32_t)n < HAP_RING_N - at ? (uint32_t)n : HAP_RING_N - at;
        if (game_haptics_io(HAP_SPK + at * 4, sp, first * 4, 1)) return -1;
        if ((uint32_t)n > first && game_haptics_io(HAP_SPK, sp + first, (n - first) * 4, 1)) return -1;
    }
    for (int k = 0; k < n; k++) {   // (hwave stays under its cap; a bad sample must never reach the game's mix)
        float v = buf[k];
        buf[k] = v == v ? (v > HWAVE_CAP_MAX ? HWAVE_CAP_MAX : v < -HWAVE_CAP_MAX ? -HWAVE_CAP_MAX : v) : 0;
    }
    g_vcur = haptics_ramp(g_vcur, vtarget(), buf, n);   // vehicle only: its gain (1 otherwise: unchanged)
    rec_put(t_slots - hoff, buf, n, g_vcur);
    for (int k = 0; k < n; k++) { int q = (int)(fabsf(buf[k]) * 10000); if (q > pk) pk = q; }
    if (pk > atomic_load(&g_peak_q)) atomic_store(&g_peak_q, pk);
    uint32_t at = h.wpos % HAP_RING_N, first = (uint32_t)n < HAP_RING_N - at ? (uint32_t)n : HAP_RING_N - at;
    if (game_haptics_io(HAP_HDR + at * 4, buf, first * 4, 1)) return -1;
    if ((uint32_t)n > first && game_haptics_io(HAP_HDR, buf + first, (n - first) * 4, 1)) return -1;
    uint32_t w = h.wpos + (uint32_t)n;   // (the samples first, then the position that hands them over)
    if (game_haptics_io(4, &w, 4, 1)) return -1;
    atomic_fetch_add(&g_written, n); atomic_fetch_add(&g_ours, ours);
    return 1;
}

void kwrap_name(const char *name) __attribute__((weak));   // (kwrap.c: the console build only)
static void *thread(void *arg) {
    (void)arg;
    if (kwrap_name) kwrap_name("haptics");
    for (;;) {
        int r = haptics_pump(now_s());
        usleep(r < 0 ? 50000 : 2000);   // (a grain is 5.3 ms; the ring holds three ahead)
    }
    return NULL;
}
int haptics_start(haptics_log_fn log) {
    g_log = log;
    pthread_t t;
    if (pthread_create(&t, NULL, thread, NULL)) return -1;
    pthread_detach(t);
    return 0;
}

void haptics_stats(char *out, int n) {
    static const char *src[3] = { "not active", "your music", "a game station" };
    int a = atomic_load(&g_active);
    long w = atomic_load(&g_written), o = atomic_load(&g_ours);
    int k = snprintf(out, n, "haptics %s, strength %d%%, sync %+d ms (TV delay %d ms), lead car %d / foot %d ms, source %s; fed %ld frames, wrote %ld (%ld ours, peak %.3f), dropped %ld, resyncs %ld",
                     atomic_load(&g_on) ? "HD" : "off", atomic_load(&g_strength), atomic_load(&g_sync), atomic_load(&g_tvdelay), atomic_load(&g_lead[0]), atomic_load(&g_lead[1]),
                     src[a >= 0 && a <= 2 ? a : 0], atomic_load(&g_fed), w, o, atomic_load(&g_peak_q) / 10000.0, atomic_load(&g_dropped), atomic_load(&g_resyncs));
    hap_hdr h;
    if (k > 0 && k < n && game_haptics_ring() && !game_haptics_io(0, &h, sizeof h, 0)) {
        uint32_t pb = h.peak_bits; float peak; memcpy(&peak, &pb, 4);
        k += snprintf(out + k, n - k, "; ring %s, queued %u, game calls %u, mixed %u, too little queued %u, not PCM %u, game's own peak %.3f, port %llx",
                 h.on == HAP_MAGIC ? "on" : "off", h.wpos - h.rpos, h.calls, h.mixed, h.empty, h.bad, peak, (unsigned long long)h.port);
        if (k > 0 && k < n) k += snprintf(out + k, n - k, "; controller speaker %s (haptics %d ms ahead, timing nudged %ld times, fed %ld, calls %u, mixed %u, too little queued %u, not PCM %u)",
                                          h.spk_on == HAP_SPK_MAGIC ? "through the game" : atomic_load(&g_spk) ? "wanted" : "off", atomic_load(&g_feel), atomic_load(&g_spk_slips), atomic_load(&g_spk_fed), h.spk_calls, h.spk_mixed, h.spk_empty, h.spk_bad);
    } else if (k > 0 && k < n) k += snprintf(out + k, n - k, "; not hooked");
    if (atomic_load(&g_vehicle) && k > 0 && k < n)
        snprintf(out + k, n - k, "; vehicle only: gain %.2f (%s %.1f m)", g_vg, g_vs.in_car ? "in a vehicle" : g_vs.dist >= 0 ? "on foot, vehicle radio at" : "no vehicle radio", g_vs.in_car || g_vs.dist < 0 ? 0 : g_vs.dist);
}

// Vehicle only, 20 times a second while HD Haptics is on: where the vehicle radios are -> the writer's target gain, and
// a log line when it moves (what one console run needs to check the gain)
static void vehicle_tick(double now) {
    static double t, log_t; static float said = -1; static int said_where = -1;
    if (now - t < 0.05) return;
    t = now;
    hap_vsense s = { .dist = -1, .fade = 1, .duck = -1 };
    int src = atomic_load(&g_active);
    float g = 0;
    if (src && !game_haptics_vsense(src, &s)) g = haptics_vgain(&s);
    else { memset(&s, 0, sizeof s); s.dist = -1; s.fade = 1; s.duck = -1; }
    haptics_vgain_set(g);
    g_vs = s; g_vg = g;
    rec_vsense(now, &s, g);
    int where = !src ? 0 : s.in_car ? 1 : s.dist >= 0 ? 2 : 3;
    if (g_log && now - log_t >= 0.5 && (where != said_where || fabsf(g - said) >= 0.05f)) {
        log_t = now; said = g; said_where = where;
        static const char *what[4] = { "nothing playing", "in a vehicle, its radio on", "on foot", "no vehicle radio playing it" };
        if (where == 2)
            g_log("haptics: vehicle gain %.2f: on foot, nearest vehicle radio %.1f m (%d playing), its fade %.2f, game radio level %.2f",
                  g, s.dist, s.cars, s.fade, s.duck);
        else g_log("haptics: vehicle gain %.2f: %s (fade %.2f, game radio level %.2f)", g, what[where], s.fade, s.duck);
    }
}

void haptics_port_text(char *out, int n) {
    hap_dev d;
    if (game_haptics_dev(&d)) { snprintf(out, n, "no audio device yet"); return; }
    snprintf(out, n, "device %llx: AudioOut2 %u, haptics port %llx (type %u, %u ch, connected %u), grain %llx, PadHaptics submix %d of %u",
             (unsigned long long)d.dev, d.ao2, (unsigned long long)d.port, d.type, d.ch, d.conn, (unsigned long long)d.pcm, d.submix, d.subs);
}

// The hook (main thread) and what a console test needs to read in the log: the game's submit rate on the port we hook
// (256 frames at 48 kHz: 187.5 a second), whether that port is the device's type-6 stereo port, the game's own peak
// on it (does GTA send haptics there at all), and how much of ours went in.
void haptics_tick(double now, int want) {
    static int in, tries, said_mix, checks; static double try_t, log_t; static hap_hdr last;
    rec_drain();
    if (want && atomic_load(&g_vehicle)) vehicle_tick(now);
    if (!want) {
        if (in) { game_haptics_hook(0); in = 0; }
        tries = 0;
        return;
    }
    if (!in) {
        if (tries >= 20 || now - try_t < 3) return;
        try_t = now; tries++;
        if (game_haptics_hook(1)) {
            if (g_log) g_log(tries < 20 ? "haptics: no hook yet (try %d of 20)" : "haptics: no hook after %d tries: HD Haptics can't work this run (turn it off and on to try again)", tries);
            return;
        }
        in = 1; log_t = now - 8; checks = 0; said_mix = 0;   // (the first check 2 s after the hook)
        memset(&last, 0, sizeof last);
        game_haptics_io(0, &last, sizeof last, 0);
        return;
    }
    if (now - log_t < (checks < 6 ? 10 : 60)) return;
    double dt = now - log_t; log_t = now;
    hap_hdr h; hap_dev d;
    if (game_haptics_io(0, &h, sizeof h, 0)) return;
    uint32_t z = 0; game_haptics_io(0x1C, &z, 4, 1);   // (the game's peak: per check)
    float peak; memcpy(&peak, &h.peak_bits, 4);
    int dev_ok = !game_haptics_dev(&d);
    double rate = (h.calls - last.calls) / dt, mixed = (h.mixed - last.mixed) / dt, empty = (h.empty - last.empty) / dt;
    if (g_log) {
        g_log("haptics: check %d: the game submits %.1f grains/s on the hooked call (expect 187.5), mixed %.1f/s, too little queued %.1f/s, not PCM %u; "
              "the game's own peak %.3f; port %llx%s, grain %llx%s",
              ++checks, rate, mixed, empty, h.bad - last.bad, peak, (unsigned long long)h.port,
              !dev_ok ? "" : h.port == d.port ? " (= the device's haptics port)" : " (NOT the device's haptics port)",
              (unsigned long long)h.pcm, !dev_ok ? "" : h.pcm == d.pcm ? " (= its grain)" : " (NOT its grain)");
        if (dev_ok && checks == 1)
            g_log("haptics: the port: AudioOut2 %u, type %u, %u ch, connected %u, PadHaptics submix %d (type 6 / 2 ch / connected 1 / submix >= 0: the actuators' port)",
                  d.ao2, d.type, d.ch, d.conn, d.submix);
        if (rate < 1) g_log("haptics: the game isn't calling the hooked submit: its AudioOut2 output may be off (AudioOut2 %u), or the pad isn't connected", dev_ok ? d.ao2 : 0);
        if (h.mixed != last.mixed && !said_mix++) g_log("haptics: our waveform is going into the game's haptics grains");
    }
    last = h;
}
