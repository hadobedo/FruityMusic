// parked.h - Settings "On foot" Off, and you get out of a car playing FruityMusic: the music keeps going from the
// parked car, as a game station does. Only the decisions live here (no game reads), so tests/parked.c can drive them;
// main.c's poll_game feeds it what it sees 20 times a second and carries out what it returns.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#pragma once

enum { PK_NONE, PK_PLAYING, PK_QUIET };   // not parked / the parked car plays ours / out of its earshot (paused by us)
enum {                                    // what pk_step asks for (bits)
    PK_A_START    = 1,    // out of the car: it keeps playing (no pause, nothing carried to the on-foot radio)
    PK_A_FOOT_OFF = 2,    // the on-foot radio off (it came on as you got out)
    PK_A_PAUSE    = 4,    // pause the music (we paused it: getting in, or on foot On again, plays it again)
    PK_A_PLAY     = 8,    // play it again (we paused it)
    PK_A_FOOT_ON  = 16,   // on foot is On again: the on-foot radio plays our station
    PK_A_END      = 32,   // not parked any more (p->why says why)
};
enum { PK_WHY_NONE, PK_WHY_GONE, PK_WHY_OFF, PK_WHY_RETUNED, PK_WHY_FAR, PK_WHY_NEAR, PK_WHY_IN, PK_WHY_FOOT, PK_WHY_HAND };
#define PK_GRACE   2.0    // (s) after getting out: its radio may read off while the game settles (and we undo its off)
#define PK_LOST    1.0    // (s) the car not playing ours this long: over
#define PK_FAR     3.0    // (s) no stream of ours this long (the game dropped the car's sound): out of earshot
#define PK_NEAR    0.5    // (s) its stream back this long: in earshot again
#define PK_FOOT_T  3.0    // (s) after getting out: the on-foot radio turned off if it comes on

typedef struct { int state, why; double t_out, t_bad, t_nostream, t_stream, t_foot; } parked;
typedef struct {
    int in_vehicle, got_out;   // now in a vehicle; this tick is the one you got out on
    int foot_set, car_set;     // Settings "On foot" / "In a vehicle" (1 on)
    int armed;                 // just before getting out, the car's radio played our station (game_parked_arm)
    int user_paused;           // the music is paused (by hand or by us)
    int car;                   // on foot: game_parked(): 1 plays ours, 0 its radio off, -1 gone, -2 retuned, -3 none
    int stream;                // our station's stream is there to feed (pt_active: the parked car's, once out)
    int radio_on;              // the player's own radio is on (on foot: the on-foot radio)
    int foot_off;              // on foot, Settings "On foot" just went Off: the car you left still counts as "in a car"
} pk_in;

static inline int pk_step(parked *p, const pk_in *in, double t) {
    if (p->state == PK_NONE) {
        // out with On foot Off, or On foot turned Off later while the car you left still plays ours (car == 1: no
        // settling grace then): the music goes on from that car; only the on-foot radio goes off
        int edge = in->got_out ? in->car >= 0 : in->foot_off && in->car == 1;
        if (edge && !in->in_vehicle && !in->foot_set && in->car_set && in->armed && !in->user_paused) {
            *p = (parked){ PK_PLAYING, PK_WHY_NONE, t, 0, 0, 0, 0 };
            return PK_A_START;
        }
        return 0;
    }
    int was = p->state;
    if (in->in_vehicle) { p->state = PK_NONE; p->why = PK_WHY_IN; return PK_A_END; }   // (main.c plays it again if we paused it)
    if (in->foot_set) { p->state = PK_NONE; p->why = PK_WHY_FOOT; return PK_A_END | PK_A_FOOT_ON; }
    int bad = in->car < 0 || (in->car == 0 && t - p->t_out >= PK_GRACE);
    if (!bad) p->t_bad = 0;
    else if (!p->t_bad) p->t_bad = t;
    if (p->t_bad && t - p->t_bad >= PK_LOST) {
        p->state = PK_NONE;
        p->why = in->car == -2 ? PK_WHY_RETUNED : in->car == 0 ? PK_WHY_OFF : PK_WHY_GONE;
        return PK_A_END | (was == PK_PLAYING && !in->user_paused ? PK_A_PAUSE : 0);
    }
    if (in->stream) { p->t_nostream = 0; if (!p->t_stream) p->t_stream = t; }
    else { p->t_stream = 0; if (!p->t_nostream) p->t_nostream = t; }
    int a = 0;
    if (was == PK_PLAYING) {
        if (in->radio_on && t - p->t_out < PK_FOOT_T && t - p->t_foot >= 0.3) { p->t_foot = t; a |= PK_A_FOOT_OFF; }
        if (in->user_paused) { p->t_nostream = 0; return a; }   // paused by hand: wait for Play (the car checks go on)
        if (p->t_nostream && t - p->t_nostream >= PK_FAR) { p->state = PK_QUIET; p->why = PK_WHY_FAR; a |= PK_A_PAUSE; }
        return a;
    }
    // quiet: paused by us
    if (!in->user_paused) { p->state = PK_NONE; p->why = PK_WHY_HAND; return PK_A_END; }   // Play by hand: plays on, as Off does
    if (p->t_stream && t - p->t_stream >= PK_NEAR) { p->state = PK_PLAYING; p->why = PK_WHY_NEAR; p->t_nostream = 0; return PK_A_PLAY; }
    return 0;
}
