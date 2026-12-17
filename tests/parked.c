// parked.c - offline test of src/parked.h: Settings "On foot" Off, out of a car playing FruityMusic, the music keeps
// going from the parked car. A small world (the car, its stream, the on-foot radio, the music's pause) is stepped 20
// times a second the way main.c's poll_game does, and pk_step's actions are applied to it as main.c applies them.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#include <stdio.h>
#include <string.h>
#include "../src/parked.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

typedef struct {
    parked pk; double t;
    int in_vehicle, foot_set, car_set, armed, paused, by_us, car, stream, radio_on;
    int starts, pauses, plays, foot_offs, foot_ons, ends, last_why;
} world;

static void w_init(world *w) { memset(w, 0, sizeof *w); w->in_vehicle = 1; w->car_set = 1; w->armed = 1; w->car = 1; w->stream = 1; }
static void tick(world *w, int got_out) {
    static int last_foot = -1; int foot_off = last_foot == 1 && !w->foot_set && !w->in_vehicle; last_foot = w->foot_set;
    pk_in in = { w->in_vehicle, got_out, w->foot_set, w->car_set, w->armed, w->paused, w->in_vehicle ? -3 : w->car, w->stream, w->radio_on, foot_off };
    int a = pk_step(&w->pk, &in, w->t);
    if (a & PK_A_START) w->starts++;
    if (a & PK_A_FOOT_OFF) { w->foot_offs++; w->radio_on = 0; }
    if (a & PK_A_PAUSE) { w->pauses++; w->paused = 1; w->by_us = 1; }
    if (a & PK_A_PLAY) { w->plays++; w->paused = 0; w->by_us = 0; }
    if (a & PK_A_FOOT_ON) { w->foot_ons++; w->radio_on = 1; }
    if (a & PK_A_END) { w->ends++; w->last_why = w->pk.why; }
    // main.c's Off block: where it's on again (in a car with "In a vehicle" on, or on foot with On), what we paused plays
    if (w->by_us && w->paused && (w->in_vehicle ? w->car_set : w->foot_set)) { w->paused = 0; w->by_us = 0; }
    w->t += 0.05;
}
static void run(world *w, double secs) { for (double end = w->t + secs; w->t < end - 1e-9; ) tick(w, 0); }
static void get_out(world *w) { w->in_vehicle = 0; tick(w, 1); }

int main(void) {
    world w;

    // out with on foot On (the on-foot radio carries ours), then On foot turned Off while the parked car still plays
    // ours: no pause, the parked car keeps it going, only the on-foot radio goes off
    w_init(&w); w.foot_set = 1; w.t = 100; run(&w, 1);
    get_out(&w); w.radio_on = 1; run(&w, 5);
    CHECK(w.starts == 0 && w.pk.state == PK_NONE, "foot on: not parked (%d)", w.pk.state);
    w.foot_set = 0; run(&w, 0.1);
    CHECK(w.starts == 1 && w.pk.state == PK_PLAYING && !w.paused, "foot turned off: parked, playing (starts %d state %d paused %d)", w.starts, w.pk.state, w.paused);
    run(&w, 1);
    CHECK(w.foot_offs >= 1 && !w.radio_on, "foot turned off: the on-foot radio off (%d)", w.foot_offs);
    run(&w, 20);
    CHECK(!w.paused && w.pauses == 0, "foot turned off: 20 s and never paused");
    // ...but if the car you left isn't playing ours any more, nothing starts (main.c pauses as Off does)
    w_init(&w); w.foot_set = 1; w.t = 100; get_out(&w); run(&w, 2); w.car = -2; w.foot_set = 0; run(&w, 2);
    CHECK(w.starts == 0 && w.pk.state == PK_NONE, "foot turned off, car retuned: not parked (%d)", w.pk.state);

    // out with on foot Off, our station on in the car: it keeps playing; the on-foot radio (on as you got out) goes off
    w_init(&w); w.t = 100; run(&w, 1); w.radio_on = 1;
    get_out(&w);
    CHECK(w.starts == 1 && w.pk.state == PK_PLAYING, "out: parked, playing (starts %d state %d)", w.starts, w.pk.state);
    run(&w, 30);
    CHECK(!w.paused && w.pauses == 0, "out: 30 s and never paused");
    CHECK(w.foot_offs == 1 && !w.radio_on, "out: the on-foot radio off once (%d)", w.foot_offs);

    // ...the game settling right after getting out: its radio off for 1.5 s, our stream there only after 1.2 s
    w_init(&w); w.t = 100; get_out(&w); w.car = 0; w.stream = 0;
    run(&w, 1.2); w.stream = 1; run(&w, 0.3); w.car = 1; run(&w, 10);
    CHECK(w.pk.state == PK_PLAYING && !w.paused, "settling: still playing (state %d paused %d)", w.pk.state, w.paused);

    // the car stops playing ours: paused, about a second later, and not parked any more
    static const struct { int car; int why; const char *what; } stop[] = {
        { -1, PK_WHY_GONE, "gone" }, { 0, PK_WHY_OFF, "radio off" }, { -2, PK_WHY_RETUNED, "retuned" } };
    for (int i = 0; i < 3; i++) {
        w_init(&w); w.t = 100; get_out(&w); run(&w, 5);
        w.car = stop[i].car; run(&w, 0.8);
        CHECK(!w.paused, "%s: not yet paused after 0.8 s", stop[i].what);
        run(&w, 0.4);
        CHECK(w.paused && w.pauses == 1 && w.pk.state == PK_NONE && w.last_why == stop[i].why, "%s: paused (paused %d state %d why %d)",
              stop[i].what, w.paused, w.pk.state, w.last_why);
        w.in_vehicle = 1; run(&w, 0.2);   // getting in a car again plays it again (as today's Off)
        CHECK(!w.paused, "%s: in a car again, playing", stop[i].what);
    }

    // back in the same car: not parked any more, never paused, nothing for main.c to undo
    w_init(&w); w.t = 100; get_out(&w); run(&w, 20);
    w.in_vehicle = 1; run(&w, 1);
    CHECK(w.pk.state == PK_NONE && w.last_why == PK_WHY_IN && w.pauses == 0 && !w.paused, "back in: playing, not parked (why %d)", w.last_why);

    // on foot On again while out: the on-foot radio plays our station, not parked any more
    w_init(&w); w.t = 100; get_out(&w); run(&w, 10);
    w.foot_set = 1; run(&w, 1);
    CHECK(w.foot_ons == 1 && w.radio_on && w.pk.state == PK_NONE && w.last_why == PK_WHY_FOOT && !w.paused, "foot on: on-foot radio on (%d)", w.foot_ons);
    run(&w, 10);
    CHECK(w.pauses == 0 && w.foot_ons == 1, "foot on: nothing more");

    // walking away: the game drops the car's sound (no stream of ours): paused after 3 s; back near: plays again
    w_init(&w); w.t = 100; get_out(&w); run(&w, 5);
    w.stream = 0; run(&w, 2.9);
    CHECK(!w.paused, "far: not paused before 3 s");
    run(&w, 0.2);
    CHECK(w.paused && w.pk.state == PK_QUIET, "far: paused (state %d)", w.pk.state);
    run(&w, 30);
    CHECK(w.pauses == 1 && w.paused, "far: stays paused");
    w.stream = 1; run(&w, 0.6);
    CHECK(!w.paused && w.plays == 1 && w.pk.state == PK_PLAYING, "near: playing again (state %d)", w.pk.state);
    // far, then the car goes: stays paused; getting in plays it again
    w.stream = 0; run(&w, 4); w.car = -1; run(&w, 2);
    CHECK(w.paused && w.pk.state == PK_NONE && w.last_why == PK_WHY_GONE && w.pauses == 2, "far then gone: paused, over (why %d)", w.last_why);
    w.in_vehicle = 1; run(&w, 0.2);
    CHECK(!w.paused, "far then gone: in a car, playing");

    // paused by hand while parked: nothing done for it; Play by hand while far away: plays on, not parked any more
    w_init(&w); w.t = 100; get_out(&w); run(&w, 2);
    w.paused = 1; w.stream = 0; run(&w, 10);
    CHECK(w.pauses == 0 && w.pk.state == PK_PLAYING, "hand pause: left alone (state %d)", w.pk.state);
    w.paused = 0; run(&w, 1);
    CHECK(!w.paused && w.pk.state == PK_PLAYING, "hand play: no pause at once (it counts again from Play)");
    run(&w, 3);
    CHECK(w.paused && w.pk.state == PK_QUIET, "hand play, still far: paused 3 s later");
    w.paused = 0; w.by_us = 0; run(&w, 1);
    CHECK(w.pk.state == PK_NONE && w.last_why == PK_WHY_HAND && !w.paused, "quiet, Play by hand: plays on (why %d)", w.last_why);

    // today's behaviour stays where this doesn't apply: no parked car
    static const struct { const char *what; int foot, car_set, armed, paused, car; } no[] = {
        { "on foot On", 1, 1, 1, 0, 1 }, { "In a vehicle Off", 0, 0, 1, 0, 1 }, { "car on a game station", 0, 1, 0, 0, 1 },
        { "music paused", 0, 1, 1, 1, 1 }, { "car gone at once", 0, 1, 1, 0, -1 } };
    for (int i = 0; i < 5; i++) {
        w_init(&w); w.t = 100; w.foot_set = no[i].foot; w.car_set = no[i].car_set; w.armed = no[i].armed; w.paused = no[i].paused; w.car = no[i].car;
        get_out(&w); run(&w, 5);
        CHECK(w.starts == 0 && w.pk.state == PK_NONE && w.pauses == 0 && w.foot_offs == 0 && w.foot_ons == 0, "%s: not parked", no[i].what);
    }

    if (fails) { printf("parked test: %d FAILED\n", fails); return 1; }
    printf("parked test: ok\n");
    return 0;
}
