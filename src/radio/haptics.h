// HD Haptics: the controller's actuators follow the music (hwave.c), mixed into GTA VI's own haptics output.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later.
//
// The music goes through the waveform generator as it is handed over (the same places as rumble_feed), each sample
// tagged with when its audio is heard. A thread keeps a ring in the game's memory a few grains ahead of the game's
// PadHaptics port (game.c's haptics hook adds the ring into each grain the game submits), picking the samples due
// when each slot reaches the actuators. Off (the default) or HD Haptics with a strength; there is no rumble fallback.
#pragma once
#include <stdint.h>

#define HAP_MAGIC    0x31504148u   // ring +0: "HAP1" = mix (anything else: the game's grains go out untouched)
#define HAP_RING_N   2048          // ring frames (mono float: both actuators get the same)
#define HAP_HDR      0x80u         // the samples start here
#define HAP_SPK      (HAP_HDR + HAP_RING_N * 4u)   // the controller speaker's samples (mono float, the same positions)
#define HAP_BYTES    (HAP_SPK + HAP_RING_N * 4u)
#define HAP_SPK_MAGIC    0x314B5053u   // ring +0x34: "SPK1" = the speaker ring goes into the game's pad speaker grain too
#define HAP_GRAIN    256           // frames per grain the game submits (48 kHz: 5.33 ms)
#define HAP_TARGET   (6 * HAP_GRAIN)   // frames kept queued ahead of the game (32 ms: the writer may be late by 20 ms and the game still finds a grain)
#define HAP_RATE     48000

// The ring's header (game.c's cave writes rpos and the counters; we write on and wpos)
typedef struct {
    uint32_t on, wpos, rpos, calls, mixed, empty, bad, peak_bits;
    uint64_t port, pcm;
    uint32_t nattr, spk_on, spk_mixed, spk_empty;
    uint32_t pending, spk_calls, spk_bad, pad2;
    uint64_t spk_pcm;
    uint8_t rest[0x80 - 0x58];
} hap_hdr;
_Static_assert(sizeof(hap_hdr) == HAP_HDR, "hap_hdr");

typedef void (*haptics_log_fn)(const char *fmt, ...);
int  haptics_start(haptics_log_fn log);      // the ring writer thread: 0 ok
void haptics_set(int on, int strength);      // on 0/1; strength 1..100 (% of the waveform's highest cap)
void haptics_lead(int car_ms, int foot_ms);  // from handing the PCM over to hearing it (as rumble_lead)
void haptics_tv_delay(int ms);               // the TV's delay (the controller delay setting): the actuators wait as long
void haptics_sync(int ms);                   // > 0: the actuators later, < 0: earlier (radio.txt haptics_sync_ms; not the speaker)
enum { HAPTICS_OFF, HAPTICS_LIBRARY, HAPTICS_STATION };   // (the same values as RUMBLE_OFF / _LIBRARY / _STATION)
void haptics_active(int source);
int  haptics_on(void);
int  haptics_station(void);                  // 1: game station audio is wanted (passthru feeds path 2)
// PCM as it is handed over (interleaved stereo int16). path 0 car, 1 on foot, 2 game station audio already played,
// 3 your music with when = the time the game's mixer takes its first frame (no lead added)
void haptics_feed(int path, const int16_t *pcm, long frames);
void haptics_feed_at(int path, const int16_t *pcm, long frames, double when);   // handed over at when (CLOCK_MONOTONIC s)
void haptics_flush(void);                    // a skip / seek: what was queued won't be heard
// The controller speaker in the car, through the game's own pad speaker port in the same pass as the haptics (the
// cave mixes the speaker ring into its grain): your music only, timed exactly as the haptics. on: wanted now (in the
// car, the controller copy on, your music); gain: its level 0..1 (the controller's volume and the game's duck).
void haptics_padspk(int on);
void haptics_padspk_gain(float gain);
int  haptics_padspk_on(void);
void haptics_feel(int ms);   // the haptics this many ms ahead of the controller speaker and the TV (0..80, 20 at first);
                             // it, haptics_sync and haptics_tv_delay apply mid-song, within the ring's 6 grains
int  haptics_feel_ms(void);
void haptics_stats(char *out, int n);

// ---- the parts the thread is made of (tests/haptics.c drives them without a game) ----
// The timed queue: generated samples, each with when it should reach the actuators (seconds, CLOCK_MONOTONIC).
// Ring slot k of a block that starts at t_first is due at t_first + k / 48000: samples more than HAP_LATE behind
// it are dropped, a sample due by then (or up to HAP_EARLY ahead) plays now, anything later waits (zeros). So a
// stream starts on time and then plays back to back; a chunk handed over a little late plays that much late (a game
// station's audio: HWAVE_DELAY at least), one a little early waits. Returns how many of the n frames are ours.
#define HAP_EARLY 0.001
#define HAP_LATE  0.150
int  haptics_take(double t_first, float *out, int n);
void haptics_push(const float *v, double due0, long n);   // n samples, sample i due at due0 + i / 48000
void haptics_reset_queue(void);
// One pass of the writer: reads the ring header from the game, tops the ring up to HAP_TARGET (or turns it off when
// not wanted), writes the samples then the new write position. 1: frames written, 0: nothing to do, -1: no ring.
int  haptics_pump(double now);
// ~4 times a second from the main thread: the hook in while want (retried every 3 s, 20 times), out when not, and the
// log lines that tell from one console run whether the port is the actuators' and the mix works
void haptics_tick(double now, int want);
void haptics_port_text(char *out, int n);
int  haptics_rec(int secs, const char *dir, char *out, int n);   // record what the actuators get for secs s (0: stop)    // the game's haptics port now, one line

// Vehicle only (radio.txt haptics_vehicle=1): the haptics come only from vehicles' radios, like the car's speakers. In
// your vehicle with its radio on: full strength; on foot: fades with the distance to the nearest vehicle playing the
// station the haptics follow; neither: off. Both scaled by the game's own level for the in-world radio and that
// radio's own fade. The gain ramps (HAP_V_RAMP) in the writer, so a change never clicks; off = gain 1, exactly as before.
#define HAP_V_NEAR  2.5f      // (m) full strength up to here (beside the car), then -6 dB per doubling of the distance
#define HAP_V_FADE  12.0f     // (m) from here a smooth fade to nothing...
#define HAP_V_FAR   20.0f     // (m) ...at the game's own "close" radius for a radio emitter (0x79F15D: d^2 < 400)
#define HAP_V_RAMP  0.15      // (s) a full 0..1 gain change
typedef struct {
    int   in_car;   // 1: you're in a vehicle and its radio is on
    float dist;     // on foot: metres from you (the game's listener) to the nearest vehicle playing the station; < 0 none
    float fade;     // that radio's own fade, 0..1 (emitter +0x3B8)
    float duck;     // the game's in-world radio level, 0..1 (game_radio_duck's value); < 0 unknown (counts as 1)
    int   cars;     // vehicles found playing the station (log)
} hap_vsense;
void  haptics_vehicle(int on);
int   haptics_vehicle_on(void);
float haptics_vgain(const hap_vsense *s);                   // the gain for what the game reports, 0..1
float haptics_ramp(float cur, float target, float *v, int n);   // scales v[n] while cur moves to target; returns cur
void  haptics_vgain_set(float target);                      // the writer's target (tests; haptics_tick sets it live)
// What this needs from game.c: where the vehicle radios are for the source (HAPTICS_LIBRARY / _STATION): 0 ok
int   game_haptics_vsense(int source, hap_vsense *s);

// What this needs from game.c (its haptics hook): the hook, the ring's address (0: not hooked), reads / writes in it,
// and the game's haptics output as it is now
int  game_haptics_hook(int on);
uint64_t game_haptics_ring(void);
int  game_haptics_io(uint32_t off, void *buf, uint32_t n, int write);
typedef struct {
    uint64_t dev, port, pcm;   // the audio device, its PadHaptics port (-1 none), the grain it hands that port
    uint32_t ch, subs;         // the port's channels (2), the device's submix count
    uint16_t type;             // the port's AudioOut2 type (6)
    int16_t submix;            // the PadHaptics submix's index (-1: not made)
    uint8_t ao2, conn;         // AudioOut2 output on; the port has a device
} hap_dev;
int  game_haptics_dev(hap_dev *d);
