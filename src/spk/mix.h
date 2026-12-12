// Per-connection speaker queues. Caller holds the service mutex.
#pragma once
#include "proto.h"

#define GRAIN 256
#define RCAP 48000
#define DCAP 24000
#define CLIENTS 4

struct frame { int16_t l, r, pad; };
struct stream {
    struct frame queue[RCAP], delay[DCAP];
    int head, count, pos, history;
    int route, vol, padvol, sync, playing, idle, version, buses;
};

static void flush(struct stream *s) {
    s->head = s->count = s->pos = s->history = s->playing = s->idle = 0;
}
static void enqueue(struct stream *s, const int16_t *p, int n, int buses) {
    s->buses = buses;
    for (int i = 0; i < n; i++, p += buses ? 3 : 2) {
        struct frame *f = &s->queue[(s->head + s->count++) % RCAP];
        *f = (struct frame){p[0], p[1], buses ? p[2] : (p[0] + p[1]) / 2};
    }
}

struct mix { int tv[GRAIN * 2], pad[GRAIN]; };
static int16_t clip(int v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : v; }

static int mix_stream(struct stream *s, struct mix *m) {
    if (!s->route) return 0;
    if (!s->playing && s->count < (s->buses ? 1 : 4800)) return 0;
    s->playing = 1;
    if (s->count) s->idle = 0;
    else if (++s->idle > 3 * 48000 / GRAIN) { flush(s); return 0; }

    int ms = s->sync > 500 ? 500 : s->sync < -500 ? -500 : s->sync;
    int d = (ms < 0 ? -ms : ms) * 48;
    int pv = s->padvol < 0 ? s->vol : s->padvol;
    int mask = 0;
    for (int i = 0; i < GRAIN; i++) {
        struct frame f = {0};
        if (s->count) {
            f = s->queue[s->head];
            s->head = (s->head + 1) % RCAP;
            s->count--;
        }
        struct frame tv = f, pad = f;
        if (d && (s->route & SPK_PAD)) {
            struct frame late = {0};
            if (s->history >= d) late = s->delay[(s->pos + DCAP - d) % DCAP];
            else s->history++;
            s->delay[s->pos] = f;
            s->pos = (s->pos + 1) % DCAP;
            if (ms > 0) tv = late;
            else pad = late;
        }
        if ((s->route & SPK_TV) && (tv.l || tv.r)) {
            m->tv[2*i] += tv.l * s->vol / 32768;
            m->tv[2*i+1] += tv.r * s->vol / 32768;
            mask |= SPK_TV;
        }
        if ((s->route & SPK_PAD) && pad.pad) {
            m->pad[i] += pad.pad * pv / 32768;
            mask |= SPK_PAD;
        }
    }
    return mask;
}
