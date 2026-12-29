#include <math.h>
// spk.c - FruityFish's side of the speaker service (service.c, run inside SceShellUI).
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
//
// On foot (no car stereo stream; the radio stops without headphones) our queue goes to the service instead of the
// game: TV, controller speaker or both (foot_out). In the car the game plays the radio; with pad_car on, the
// controller speaker gets a copy of it too. The service is injected once (it then stays, idle, until SPK_QUIT).
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include "../radio/game.h"
#include "../radio/passthru.h"
#include "../radio/haptics.h"
#include "inject.h"
#include "shellui_turn.h"
#include "copy_clock.h"
#include "copy_fade.h"
#include "proto.h"
#include "spk.h"

extern const uint8_t spk_service_elf[];   // blob.S: the service, built from service.c

static void (*L)(const char *fmt, ...);
static atomic_int g_padvol = -1;   // the controller's own volume 0..100 (-1: the TV's), a v7 service
static atomic_int g_foot = 1, g_out = SPK_TV, g_padcar, g_vol = 100, g_quit, g_flush, g_sync, g_carlead;
void spk_carlead(int ms) { atomic_store(&g_carlead, ms); }
static atomic_int g_ourlead;
// your music in the car on the controller: through the game's own pad speaker port, in the same pass as the haptics
// (haptics_padspk), instead of this service's car copy. 0: the car copy as before.
static atomic_int g_gamepath = 1;
void spk_gamepath(int on) { atomic_store(&g_gamepath, on != 0); }
void spk_ourlead(int ms) { atomic_store(&g_ourlead, ms); }
static int g_sent_padvol = -1;
static atomic_int g_fd = -1;
static int g_tried, g_route = -1, g_sent_vol = -1, g_sent_sync = -100000;
static pthread_t g_th;

void spk_set(int foot, int out, int pad_car, int vol, int sync_ms) {
    // an output setting changed (on foot, its output, the controller in a vehicle): the service drops its ~1 s queue,
    // so the change is heard at once (the controller kept playing what it held)
    int ch = atomic_exchange(&g_foot, foot) != foot;
    ch |= atomic_exchange(&g_out, out & 3) != (out & 3);
    ch |= atomic_exchange(&g_padcar, pad_car) != pad_car;
    if (ch) atomic_store(&g_flush, 1);
    atomic_store(&g_vol, vol);
    atomic_store(&g_sync, sync_ms);
}
int spk_connected(void) { return g_fd >= 0; }

static uint32_t g_svc;   // the connected service's version (5: no SPK_STAT)
void spk_padvol(int vol) { atomic_store(&g_padvol, vol); }
int spk_version(void) { return g_fd >= 0 ? (int)g_svc : 0; }
static int g_may_upgrade;   // replace an older service: only with no game running (injection pauses ShellUI)
static double mono_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
// The car copy's timing (copy_clock.h): a model of the service's queue, kept by every message that changes it
static struct copy_clock g_clock = { .step = 1.0 };
static int msg(uint32_t type, uint32_t len, const void *data) {   // header and data in one send
    static uint8_t b[sizeof(struct spk_hdr) + 1024 * 4];
    struct spk_hdr h = { SPK_MAGIC, type, len };
    size_t n = sizeof h;
    if (data && len > sizeof b - n) return -1;
    memcpy(b, &h, n);
    if (data) { memcpy(b + n, data, len); n += len; }
    for (size_t o = 0; o < n; ) { ssize_t k = send(g_fd, b + o, n - o, MSG_NOSIGNAL); if (k <= 0) return -1; o += (size_t)k; }
    if (type == SPK_PCM) copy_clock_sent(&g_clock, mono_now(), len / 4);
    else if (type == SPK_FLUSH || (type == SPK_ROUTE && (int)len != g_route)) copy_clock_flushed(&g_clock);
    return 0;
}
static int buffer_level(uint32_t *frames) {
    if (!msg(SPK_STAT, 0, NULL) && recv(g_fd, frames, sizeof *frames, MSG_WAITALL) == sizeof *frames) return 0;
    L("spk: no buffer reply");
    return -1;
}
// The controller speaker turns a step in its signal into a pop and a buzz you feel in your hands: what goes to the
// service starts with a FADE ramp up from silence and ends with one down to it (the last frame sent, faded out), and a
// flush / route / sync change waits until the service has played that ramp (drain).
#define FADE 720                                   // 15 ms
static int16_t g_lastf[2];                         // the last frame sent
static int g_live;                                 // PCM went out since the last ramp to silence
static long g_fin;                                 // frames into the fade-in (FADE: none running)
static double g_sent_t = -1;                       // when PCM last went out (CLOCK_MONOTONIC s)
static void drop(void) { if (g_fd >= 0) close(g_fd); g_fd = -1; pt_tvmute(0); g_route = -1; g_sent_vol = -1; g_sent_padvol = -1; g_sent_sync = -100000;
                         g_live = 0; g_fin = 0; copy_clock_flushed(&g_clock); }
static float ramp(long i) { float x = (float)i / FADE; return x * x * (3 - 2 * x); }   // 0..1, smooth at both ends
static void fade_in(int16_t *p, long n) {
    for (long i = 0; i < n && g_fin < FADE; i++, g_fin++) { float g = ramp(g_fin); p[2 * i] = (int16_t)(p[2 * i] * g); p[2 * i + 1] = (int16_t)(p[2 * i + 1] * g); }
}
static int fade_tail(void) {   // after what the service holds: the last frame down to silence; what comes next fades in
    if (g_fd < 0 || !g_live) return 0;
    static int16_t t[FADE * 2];
    for (long i = 0; i < FADE; i++) { float g = ramp(FADE - 1 - i); t[2 * i] = (int16_t)(g_lastf[0] * g); t[2 * i + 1] = (int16_t)(g_lastf[1] * g); }
    g_live = 0; g_fin = 0; g_sent_t = mono_now();
    return msg(SPK_PCM, FADE * 4, t);
}
// wait until the service has played what it holds (it drops it on a flush or a route change); delay: also until it is
// out of the controller's delay line (the sync: a sync or route change resets that line)
static int drain(int delay) {
    if (g_fd < 0 || g_sent_t < 0 || mono_now() - g_sent_t > 1.5) return 0;   // (silent for a while: nothing left)
    int d = delay && (g_route & SPK_PAD) && g_sent_sync > -100000 ? abs(g_sent_sync) : 0;
    if (d > 500) d = 500;
    if (g_svc < 6) { usleep((unsigned)(150 + d) * 1000); return 0; }
    for (int i = 0; i < 40; i++) {
        uint32_t lv = 0; if (buffer_level(&lv)) return -1;
        if (lv < 256) break;                               // (one grain: the service pads it with silence)
        usleep(lv > 48 * 20 ? 20000 : lv * 1000 / 48);
    }
    usleep((unsigned)(12 + d) * 1000);                     // the port's last grains (and the delay line)
    return 0;
}
static int soft_stop(int delay) { return fade_tail() || drain(delay) ? -1 : 0; }
static int silence(long n) {   // n frames of silence (the car copy is early); what comes next fades in
    static const int16_t z[1024 * 2];
    for (long k; n > 0; n -= k) { k = n < 1024 ? n : 1024; if (msg(SPK_PCM, (uint32_t)k * 4, z)) return -1; }
    g_lastf[0] = g_lastf[1] = 0; g_live = 0; g_fin = 0; g_sent_t = mono_now();
    return 0;
}

static int try_connect(void) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons(SPK_PORT); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&a, sizeof a)) { close(s); return -1; }
    int sb = 16384, one = 1;
    setsockopt(s, SOL_SOCKET, SO_SNDBUF, &sb, sizeof sb);
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    struct timeval tv = { 2, 0 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    struct timeval send_timeout = { 0, 250000 };
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &send_timeout, sizeof send_timeout);
    g_fd = s;
    uint32_t v = 0;
    if (msg(SPK_HELLO, SPK_VERSION, NULL) || recv(s, &v, 4, MSG_WAITALL) != 4) { L("spk: no reply from the service"); drop(); return -1; }
    if (!g_may_upgrade && (v < 5 || v > SPK_VERSION)) { drop(); return -1; }
    if (v != SPK_VERSION && g_may_upgrade) {   // stop it, a new one is injected below
        L("spk: service version %u, want %d: replacing it", v, SPK_VERSION);
        msg(SPK_QUIT, 0, NULL); drop(); usleep(300000);
        return -1;
    }
    g_svc = v;
    if (v != SPK_VERSION) L("spk: connected to the speaker service v%u (v%d is loaded with no game running)", v, SPK_VERSION);
    else L("spk: connected to the speaker service");
    return 0;
}

// Injection only from spk_prepare (FruityFish's start, before it touches the game): ShellUI is paused for a few
// seconds while the service is loaded, and a failure there would take the game down. Mid-session: connect only.
static int g_may_inject;
#define TURN_WAIT_MS 10000
static int load_service(void) {   // with the turn (shellui_turn.h)
    g_tried++;
    pid_t pid = inj_find("SceShellUI");
    if (pid < 0) { L("spk: SceShellUI not found"); return -1; }
    L("spk: starting the speaker service in SceShellUI (pid %d)", (int)pid);
    if (inj_run(pid, spk_service_elf, L)) { L("spk: could not start the speaker service"); return -1; }
    for (int i = 0; i < 30; i++) { usleep(100000); if (!try_connect()) return 0; }
    L("spk: the service did not come up");
    return -1;
}
static int ensure(void) {
    if (g_fd >= 0) return 0;
    if (!try_connect()) return 0;
    if (!g_may_inject || g_tried >= 1) return -1;
    // One load into ShellUI at a time: FruitBasket's audiod starts the same service (shellui_turn.h). An older audiod
    // doesn't take turns, but shows as attached. Not for long: phoned doesn't start the radio for a new game while this
    // copy still runs.
    int turn, waited = 0;
    while ((turn = shellui_turn_take()) < 0 || inj_traced("SceShellUI")) {
        shellui_turn_leave(turn);
        if (!waited++) L("spk: another program is in SceShellUI: waiting for it");
        if (waited > TURN_WAIT_MS / 100 || inj_find("eboot.bin") > 0) { L("spk: SceShellUI is left alone this time"); return -1; }
        usleep(100000);
    }
    if (waited && !try_connect()) { shellui_turn_leave(turn); return 0; }   // (theirs is up)
    int r = load_service();
    shellui_turn_leave(turn);
    return r;
}

static int g_gz;
static atomic_int g_mode_now;
int spk_mode(void) { return atomic_load(&g_mode_now); }
// diagnostics ("capture"): the next 20 s of what goes to the controller in the car, as /data/fruityfish/carcopy.wav
#define CAP_FR (48000 * 20)
static int16_t g_cap[CAP_FR * 2]; static long g_capn = -1; static atomic_int g_cap_req;
void spk_capture(void) { atomic_store(&g_cap_req, 1); }
static void cap_put(const int16_t *b, long n) {
    if (atomic_exchange(&g_cap_req, 0)) { g_capn = 0; L("spk: capturing the car copy (20 s)"); }
    if (g_capn < 0) return;
    if (n > CAP_FR - g_capn) n = CAP_FR - g_capn;
    memcpy(g_cap + 2 * g_capn, b, (size_t)n * 4); g_capn += n;
    if (g_capn < CAP_FR) return;
    FILE *f = fopen("/data/fruityfish/carcopy.wav", "wb");
    if (f) {
        uint32_t db = CAP_FR * 4, v; uint16_t w;
        fwrite("RIFF", 1, 4, f); v = 36 + db; fwrite(&v, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); v = 16; fwrite(&v, 4, 1, f);
        w = 1; fwrite(&w, 2, 1, f); w = 2; fwrite(&w, 2, 1, f); v = 48000; fwrite(&v, 4, 1, f); v = 48000 * 4; fwrite(&v, 4, 1, f);
        w = 4; fwrite(&w, 2, 1, f); w = 16; fwrite(&w, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&db, 4, 1, f);
        fwrite(g_cap, 4, CAP_FR, f); fclose(f);
    }
    L("spk: car copy captured: /data/fruityfish/carcopy.wav%s", f ? "" : " (could not write)");
    g_capn = -1;
}   // 0 the game's radio only, 1 on foot, 2 the car's copy
static atomic_int g_hold;
static struct copy_fade g_cf = { COPY_FADE_OUT, 0 };   // the car copy fading out as you get out (copy_fade.h)
void kwrap_name(const char *name) __attribute__((weak));   // (kwrap.c: the console build only)
static void *thread(void *arg) {
    if (kwrap_name) kwrap_name("speaker");
    static int16_t buf[1024 * 2];
    double retry_at = 0;
    int last_mode = -1, primed = 0, stop = 0;
    double fed_t = 0, stall_q = 0;   // input last came (or the service was full); the last level check of a stall
    double last_in = 0, last_msg = 0, stat_t = 0, log_t = 0;
    double duck_poll = 0, duck_seen = 0;
    float duck = 1.0f;
    int duck_active = 0;
    long adjusted = 0;
    uint32_t lvl_min = ~0u, lvl_max = 0;
    double due_next = 0, err_min = 0, err_max = 0, err_sum = 0; long err_n = 0; int realigns = 0, exact = 0;
    // The car copy: each frame leaves the service's queue when the TV plays it, plus the user's offsets (copy_clock.h).
    while (!atomic_load(&g_quit)) {
        int st = pt_state(), ours = pt_ours(), paused = pt_paused();
        // in the car: the car stereo plays our station (a stereo stream and the radio on). Out of the car the game may keep
        // that stream (a parked car left running) but turns the radio off: that is on foot
        int in_car = st == 2 && pt_radio_on() && pt_in_vehicle();   // (headphones: the radio is on on foot)
        // on foot (or the car radio off): ours plays here whatever the car was last tuned to; a car radio on another
        // station plays that one (ours waits). Tuned to ours but its stream not up yet: stay here till it is
        // (held: getting out with a game station on, the game turns the radio off before the station is carried to the
        // on-foot radio; ours must not start in that gap: a blip of our song between the station and the station)
        // (in a vehicle with its radio off: silent, as the game's stations are; not the on-foot copy)
        int foot = atomic_load(&g_foot) && !paused && !in_car && !pt_in_vehicle() && !(pt_radio_on() && !ours) && !atomic_load(&g_hold);
        {   // just got in / out: the game switches radios (the one you get to can be off for a moment) and the main loop
            // sets the hold within 50 ms: ours doesn't start in that time unless it already plays here
            static int lv = -1; static double vt; struct timespec t2; clock_gettime(CLOCK_MONOTONIC, &t2);
            double tn = t2.tv_sec + t2.tv_nsec / 1e9; int v = pt_in_vehicle();
            if (v != lv) { lv = v; vt = tn; }
            if (foot && last_mode != 1 && tn - vt < 0.25) foot = 0;
        }
        // the controller copy: in a vehicle as pad_car says; on foot a game station follows the on-foot output (as ours)
        int veh = pt_in_vehicle(), out = atomic_load(&g_out);
        int want = veh ? atomic_load(&g_padcar) > 0 : atomic_load(&g_foot) && (out & SPK_PAD);
        // a game station on foot: our player's pause doesn't apply (it is paused whenever a game station plays); the game's does
        int gstop = ours ? paused : pt_game_paused();
        // your music in the car through the game (haptics_padspk): not this service's car copy then
        int gp = atomic_load(&g_gamepath) && veh && want && ours && in_car && !paused && !foot;
        haptics_padspk(gp);
        int car = !foot && want && ((ours && in_car && !paused && !gp) || (!ours && (pt_game_car() || (!veh && pt_radio_on() && !gstop))));
        {   // between two clips the game station has no stream for 0.1..0.3 s: stay in the car mode (no flush) through it
            static double seen; struct timespec t1; clock_gettime(CLOCK_MONOTONIC, &t1);
            double tn = t1.tv_sec + t1.tv_nsec / 1e9;
            if (car) seen = tn;
            else if (!foot && want && pt_radio_on() && !gstop && last_mode == 2 && tn - seen < 0.6) car = 1;
        }
        {   // out of a car that plays ours on (a parked car; the game's radio off for a moment counts too): the car copy
            // fades out over COPY_FADE_OUT (copy_fade.h), on the TV's timeline, instead of stopping; back in, back up
            static double fo_t; struct timespec t3; clock_gettime(CLOCK_MONOTONIC, &t3);
            double tn = t3.tv_sec + t3.tv_nsec / 1e9;
            int can = ours && st != 0 && !paused && !pt_game_paused() && !(fo_t > 0 && tn - fo_t > 1.0);   // (1 s: it ran dry)
            int was = g_cf.out, m = copy_fade_mode(&g_cf, last_mode, foot ? 1 : car ? 2 : 0, can);
            if (g_cf.out && !was) { fo_t = tn; L("spk: out of the car: the controller copy fades out (%d ms)", COPY_FADE_OUT / 48); }
            if (!g_cf.out) { if (was && m == 2) L("spk: back in the car: the controller copy back up"); fo_t = 0; }
            car = m == 2;
        }
        int mode = foot ? 1 : car ? 2 : 0;
        int route = foot ? atomic_load(&g_out) : car ? SPK_PAD : 0;
        // the controller stays connected while it's meant to play here (silence in between): closing its port makes
        // the controller's own "speaker off / on" click and buzz, each time the radio went off / on or you got in / out
        int hold = !route && want && g_fd >= 0 && g_svc >= 6 && g_route > 0 && (g_route & SPK_PAD);
        if (hold) route = SPK_PAD;
        if (mode != last_mode) {
            L("spk: %s", mode == 1 ? "on foot: playing through the speaker service" : mode == 2 ? (ours ? "in the car: copy to the controller" : veh ? "in the car: copy of the game station to the controller" : "on foot: copy of the game station to the controller") : "game radio only");
            last_mode = mode; primed = 0; atomic_store(&g_mode_now, mode);
            duck_poll = 0; stop = 1;
        }
        pt_tee(car);
        pt_divert(foot);   // first: in the car the game's ring must get our audio (and the tee its copy) while we wait
        // nothing of the last mode plays in this one: it fades out and plays out (delay line too: route and sync change
        // next), then the rest is dropped. (A plain flush cut the controller to silence: a pop and a buzz, each time
        // you got in or out or the radio went on or off)
        if (stop) { stop = 0; if (g_fd >= 0 && (soft_stop(1) || msg(SPK_FLUSH, 0, NULL))) drop(); }
        // Routing applies before a stream resolves and stays in effect through gaps between clips.
        int mute = veh ? atomic_load(&g_padcar) == 2 : (out & 3) == SPK_PAD;
        pt_tvmute(mute && want && g_fd >= 0 && pt_radio_on());
        struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
        double now = ts.tv_sec + ts.tv_nsec / 1e9;
        // The service times out idle clients after 3 s, including while the radio is between streams.
        if (g_fd >= 0 && now - last_msg > 1) {
            uint32_t vol = g_sent_vol < 0 ? 32768u : (uint32_t)g_sent_vol;
            if (msg(SPK_VOL, vol, NULL)) { drop(); continue; }
            last_msg = now;
        }
        // Both service routes take PCM before the game's category gain. Apply it at the output ports so
        // it also reaches audio already buffered by the service. The game's decoder feed stays upstream.
        if (now - duck_poll >= 0.01) {
            duck_poll = now;
            if (!game_radio_duck(&duck)) {
                duck_seen = now;
                int active = duck < 0.99f;
                if (active != duck_active) L("spk: radio duck %.3f", duck);
                duck_active = active;
            } else if (now - duck_seen >= 0.25) { duck = 1.0f; duck_active = 0; }
            pt_duck(32768);   // our station on the TV: only the game's own duck (as its stations; 0.3.0..0.3.x added two more)
            {   // diagnostics: what the duck reads (a change of 1 dB or of the reason; at most 400 lines)
                static int lines, lwhy = -9; static float ldb = 999, lmed = -9;
                int why; float db, med; game_radio_duck_info(&why, &db, &med);
                if (lines < 400 && (why != lwhy || fabsf(db - ldb) >= 1.0f || fabsf(med - lmed) >= 0.05f)) {
                    lines++; lwhy = why; ldb = db; lmed = med;
                    L("spk: duck read: %s, dialogue duck %.1f dB, Media gain %.3f -> gain %.3f",
                      why == 0 ? "ok" : why == 1 ? "no category" : why == 2 ? "no dB" : why == 3 ? "bad Media gain" : "no Media patch", db, med, duck);
                }
            }
        }
        {   // the controller's level for the game path: its own volume (or the TV's) and the game's duck, as the service's
            int pv = atomic_load(&g_padvol);
            haptics_padspk_gain((pv < 0 ? atomic_load(&g_vol) : pv) / 100.0f * duck);
        }
        if (!route) {
            pt_divert(0);
            if (g_fd >= 0 && g_route != 0) { if (msg(SPK_ROUTE, 0, NULL)) drop(); else g_route = 0; }
            usleep(20000);
            continue;
        }
        if (g_fd < 0) {
            primed = 0;
            if (now < retry_at || ensure()) { pt_divert(0); if (now >= retry_at) retry_at = now + 5; usleep(50000); continue; }
        }
        // skip / an output setting: drop the service's ~1 s too (faded out first: the route may change right after)
        if (atomic_exchange(&g_flush, 0)) { primed = 0; if (soft_stop(1) || msg(SPK_FLUSH, 0, NULL)) { drop(); continue; } }
        if (route != g_route) { if (msg(SPK_ROUTE, (uint32_t)route, NULL)) { drop(); continue; } g_route = route; }
        // the game ducks the TV radio about 6 dB under dialogue: the controller and our on-foot music dip the same, as
        // the game's stations do (0.3.0 dipped them three times as deep, about -18 dB: much more than the game's radio)
        float dk = duck;
        int vol = (int)((atomic_load(&g_vol) * 32768 / 100) * dk);
        if (vol != g_sent_vol) { if (msg(SPK_VOL, (uint32_t)vol, NULL)) { drop(); continue; } g_sent_vol = vol; }
        int pv = atomic_load(&g_padvol); pv = pv < 0 ? vol : (int)((pv * 32768 / 100) * dk);
        if (g_svc >= 7 && pv != g_sent_padvol) { if (msg(SPK_PADVOL, (uint32_t)pv, NULL)) { drop(); continue; } g_sent_padvol = pv; }
        int sync = atomic_load(&g_sync);
        // in the car the controller plays each frame `target` after the game's mixer took it: max(90, car_lead (+
        // our_lead) - sync_ms + 32) ms, as when that was a 90 ms buffer plus the service's delay line. A service that
        // reports its queue (v6) is timed by the queue alone; an older one gets the delay line as before.
        double target = 0;
        if (car) {
            int ms = atomic_load(&g_carlead) + (ours ? atomic_load(&g_ourlead) : 0) - sync + COPY_PORT_MS, d = ms - COPY_PRIME / 48;
            if (g_svc >= 6) { target = (d < 0 ? COPY_PRIME / 48 : d > 500 ? 500 + COPY_PRIME / 48 : ms) / 1000.0; sync = 0; }
            else sync = d < 0 ? 0 : d > 500 ? -500 : -d;
        }
        if (sync != g_sent_sync) { if (msg(SPK_SYNC, (uint32_t)(int32_t)sync, NULL)) { drop(); continue; } g_sent_sync = sync; }
        if (hold || pt_game_paused()) {   // nothing to play, the controller kept on: ~20 ms of silence queued (the service
            if (now - stall_q >= 0.01) {   // lets go of its ports after 3 s of running dry)
                stall_q = now; uint32_t lv = 0;
                if (buffer_level(&lv)) { drop(); continue; }
                if (lv < 960 && (g_route & SPK_PAD)) {
                    static int16_t z[480 * 2];
                    if (g_live && fade_tail()) { drop(); continue; }   // (what played last ends with the ramp first)
                    if (msg(SPK_PCM, sizeof z, z)) { drop(); continue; }
                    g_lastf[0] = g_lastf[1] = 0; g_live = 0; g_fin = 0; last_msg = now;
                }
            }
            if (hold) { usleep(5000); continue; }
        }
        int gz = pt_game_paused();                     // the pause menu: stop now (drop the service's ~1 s), hold our
        if (gz != g_gz) { g_gz = gz; if (gz && (soft_stop(0) || msg(SPK_FLUSH, 0, NULL))) { drop(); continue; } }   // queue: the song resumes
        if (gz) { primed = 0; usleep(20000); continue; }                      // where it stopped
        if (car && g_svc >= 6 && now - stat_t >= 0.05) {   // 20 times a second: where the service's queue is
            uint32_t lv = 0; double t0 = mono_now(), e;
            if (buffer_level(&lv)) { drop(); continue; }
            double t1 = mono_now();
            stat_t = t1;
            if (primed) {
                if (lv < lvl_min) lvl_min = lv; if (lv > lvl_max) lvl_max = lv;
                // (only while our audio is what's queued: after a ramp to silence the queue is ahead of it until the
                // next realign) > 0: the controller is late
                if (g_live && copy_clock_stat(&g_clock, (t0 + t1) / 2, lv, due_next, &e)) {
                    e *= 1000; if (!err_n || e < err_min) err_min = e; if (!err_n || e > err_max) err_max = e; err_sum += e; err_n++;
                }
                if (now - log_t >= 30) {
                    char tv[96] = "not measured";
                    if (err_n) snprintf(tv, sizeof tv, "%+.1f..%+.1f ms (avg %+.1f)", err_min, err_max, err_sum / err_n);
                    L("spk: car copy buffer %u..%u ms (target %d ms), rate %+.0f ppm, adjusted %+.1f ms, TV vs controller %s, realigned %d",
                      lvl_min / 48, lvl_max / 48, (int)(target * 1000 + 0.5), g_clock.rate * 1e6, adjusted / 48.0, tv, realigns);
                    log_t = now; lvl_min = ~0u; lvl_max = 0; adjusted = 0; err_n = 0; err_sum = 0; realigns = 0;
                }
            }
        }
        // The direct feed can fill the service's entire ring. Keep its 100 ms startup buffer without
        // letting PCM back-pressure delay port volume messages behind a blocked PCM write.
        if (foot && g_svc >= 6 && pt_buffered() > 0) {
            uint32_t buffered;
            if (buffer_level(&buffered)) { drop(); continue; }
            if (buffered >= 4800) { fed_t = now; usleep(4000); continue; }
        }
        double due = 0;
        long n = foot ? pt_take(buf, 1024) : pt_tee_take(buf, COPY_IN, &due);
        if (n <= 0) {
            if (car && primed && now - last_in > 0.15) primed = 0;   // a gap (between clips): what comes next starts on time
            // no input (the game station's stream gone getting in / out of a car, a gap between our tracks): before the
            // service runs dry (it pads with silence: a cut), end what it holds with the ramp down
            if (g_live && now - fed_t > 0.02 && now - stall_q >= 0.005) {
                stall_q = now; uint32_t lv = 0; int low;
                // under 30 ms left (the car copy: 12 ms, as the ramp delays what comes next and that is then dropped)
                if (g_svc >= 6) { if (buffer_level(&lv)) { drop(); continue; } low = lv < (car ? 600u : 1440u); }
                else low = now - fed_t > 0.07;
                if (low && fade_tail()) { drop(); continue; }
            }
            usleep(car ? 1000 : 5000); continue;
        }
        fed_t = now;
        if (car) last_in = now;
        int16_t *pcm = buf;
        if (car && g_svc >= 6) {
            due += target;
            // late or early by more than the servo should take on: line up at once. A start, or a jump in the game's
            // timeline (a gap or overlap between clips: the game's audio cuts there too), lines up exactly, without a ramp
            int jump = primed && fabs(due - due_next) > 0.002, lost = 0, moved = 0;
            double thr = !primed || exact || jump ? COPY_EXACT : COPY_HARD;
            for (int i = 0; i < 4 && n && !lost; i++, thr = COPY_EXACT) {
                long a = copy_clock_align(&g_clock, mono_now(), due, thr);
                exact = a != 0;   // (still off when this block is used up: the next one lines up exactly)
                if (!a) break;
                if (!moved++) realigns++;
                if (g_live && !jump) lost = fade_tail();   // what plays fades out first (its ramp is 15 ms of queue), then line up again
                else if (a > 0) lost = silence(a);
                else { long k = -a < n ? -a : n; n -= k; due += k / COPY_RATE; memmove(buf, buf + 2 * k, (size_t)n * 4); }
            }
            if (lost) { drop(); continue; }
            due_next = due + n / COPY_RATE;
            if (!n) continue;
            if (!primed) { primed = 1; g_clock.started = 0; L("spk: car copy primed (%.0f ms)", (due - now) * 1000); }
            static int16_t rs[1024 * 2];
            long m = copy_clock_pcm(&g_clock, buf, n, rs);
            adjusted += n - m;
            n = m; pcm = rs;
            if (!n) continue;
        }
        last_msg = now;
        if (car) copy_fade_apply(&g_cf, pcm, n);
        fade_in(pcm, n);
        if (car) cap_put(pcm, n);
        if (msg(SPK_PCM, (uint32_t)n * 4, pcm)) { L("spk: lost the speaker service (%d)", errno); drop(); pt_divert(0); continue; }
        g_lastf[0] = pcm[2 * (n - 1)]; g_lastf[1] = pcm[2 * (n - 1) + 1]; g_live = 1; g_sent_t = now;
    }
    pt_divert(0); pt_tee(0); pt_tvmute(0);
    if (g_fd >= 0) { soft_stop(1); msg(SPK_ROUTE, 0, NULL); drop(); }
    return arg;
}

int spk_prepare(void (*log)(const char *fmt, ...)) {
    L = log;
    int game = inj_find("eboot.bin") > 0;   // the game running: ShellUI must not pause, keep whatever service is there
    g_may_inject = !game; g_may_upgrade = !game;
    int r = ensure();
    g_may_inject = 0; g_may_upgrade = 0;
    if (r) L("spk: no speaker service: on-foot audio is off this session");
    else { msg(SPK_ROUTE, 0, NULL); g_route = 0; }
    return r;
}
int spk_start(void (*log)(const char *fmt, ...)) {
    L = log;
    return pthread_create(&g_th, NULL, thread, NULL);
}
void spk_flush(void) { atomic_store(&g_flush, 1); }
void spk_hold(int on) { atomic_store(&g_hold, on); }
void spk_stop(void) {
    atomic_store(&g_quit, 1);
    pthread_join(g_th, NULL);
}
// The game gone (after spk_stop): an older service is replaced now, so the next game gets this one. FruitBasket starts
// the radio with a game, when spk_prepare may not upgrade; this is the moment with no game running.
#define CLOSED_WAIT_MS 3000
void spk_upgrade(void (*log)(const char *fmt, ...)) {
    L = log;
    int i = 0;
    while (inj_find("eboot.bin") > 0 && i++ < 40) usleep(250000);   // the exiting game stays listed a moment
    if (i > 40) { L("spk: a game is still listed: the service is left as it is"); return; }
    if (g_svc >= SPK_VERSION) return;
    // ShellUI is busy with the closing game: it gets a moment first. A new game started meanwhile: not now
    for (i = 0; i < CLOSED_WAIT_MS / 100; i++) { usleep(100000); if (inj_find("eboot.bin") > 0) { L("spk: a new game started: the service is left as it is"); return; } }
    drop(); g_tried = 0; g_may_inject = 1; g_may_upgrade = 1;
    int r = ensure();
    g_may_inject = 0; g_may_upgrade = 0;
    if (!r) { L("spk: the speaker service is v%u for the next game", g_svc); msg(SPK_ROUTE, 0, NULL); drop(); }
}
