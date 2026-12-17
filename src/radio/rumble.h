// Bass rumble: the controller shakes with the music's kicks and bass (the game's own SET_CONTROL_SHAKE native).
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later.
#pragma once
#include <stdint.h>

typedef void (*rumble_log_fn)(const char *fmt, ...);
int  rumble_start(rumble_log_fn log);        // the shake thread: 0 ok
void rumble_set(int on, int strength);       // on 0/1; strength 1..100 (% of the cap: about half the motor's range)
void rumble_lead(int car_ms, int foot_ms);   // from handing the PCM over to hearing it (car: the game's ring; foot: the service)
enum { RUMBLE_OFF, RUMBLE_LIBRARY, RUMBLE_STATION };
void rumble_active(int source);
int rumble_station(void);
// PCM as it is handed over (interleaved stereo int16): analysed, its shakes due lead ms later. path 0 car, 1 on foot, 2 already played station audio
void rumble_feed(int path, const int16_t *pcm, long frames);
void rumble_flush(void);                     // a skip / seek: what was queued won't be heard
void rumble_stats(char *out, int n);
