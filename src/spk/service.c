// service.c - the speaker service. Runs as a thread inside SceShellUI (injected by spk.c), because only a system
// process may open the controller speaker (a payload gets 0x80260011). Plays PCM that FruityFish sends over TCP
// 127.0.0.1:SPK_PORT to the TV (the system's main output) and / or the DualSense speaker.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
//
// Never returns from main and never calls exit(): this is ShellUI. Stops with pthread_exit on SPK_QUIT.
// One receiver per connection, one shared output clock.
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <ps5/klog.h>
#include "proto.h"

int sceAudioOutOpen(int, int, int, uint32_t, uint32_t, uint32_t);
int sceAudioOutOutput(int, const void *);
int sceAudioOutClose(int);
int sceAudioOutSetVolume(int, uint32_t, int *);
int sceUserServiceGetForegroundUser(int *);
int scePthreadSetprio(pthread_t, int);
int scePthreadGetprio(pthread_t, int *);

#include "mix.h"
static struct slot { int fd, used; struct stream stream; } clients[CLIENTS];
static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_room = PTHREAD_COND_INITIALIZER, g_data = PTHREAD_COND_INITIALIZER;
static atomic_int g_quit;

#define LOG(...) klog_printf("fruityfish-spk: " __VA_ARGS__)

static uint64_t now_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000; }

static int g_tv = -1, g_pad = -1, g_open;   // audio thread only
static void set_ports(int mask) {
    if (!(mask & SPK_TV) && g_tv >= 0) { sceAudioOutOutput(g_tv, NULL); sceAudioOutClose(g_tv); g_tv = -1; }
    if (!(mask & SPK_PAD) && g_pad >= 0) { sceAudioOutOutput(g_pad, NULL); sceAudioOutClose(g_pad); g_pad = -1; }
    if ((mask & SPK_TV) && g_tv < 0) { g_tv = sceAudioOutOpen(0xFF, 0, 0, GRAIN, 48000, 1); LOG("tv port %#x\n", g_tv); }
    if ((mask & SPK_PAD) && g_pad < 0) {
        int user = -1; sceUserServiceGetForegroundUser(&user);
        g_pad = sceAudioOutOpen(user, 4, 0, GRAIN, 48000, 0); LOG("pad port %#x (user %#x)\n", g_pad, user);
    }
    g_open = mask;
}

// Keep each port warm briefly between sounds. Silent app blocks still need a clock.
static void *audio(void *arg) {
    int tv = 0, pad = 0;
    static int16_t st[GRAIN * 2], mono[GRAIN];
    int full[8] = {32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768};
    scePthreadSetprio(pthread_self(), 256);
    while (!atomic_load(&g_quit)) {
        uint64_t start = now_us();
        struct mix m = {0};
        int mask = 0, playing = 0;
        pthread_mutex_lock(&g_m);
        for (int i = 0; i < CLIENTS; i++) if (clients[i].used) {
            struct stream *s = &clients[i].stream;
            mask |= mix_stream(s, &m);
            playing |= s->playing;
        }
        pthread_cond_broadcast(&g_room);
        if (!playing && !g_open && !atomic_load(&g_quit)) pthread_cond_wait(&g_data, &g_m);
        pthread_mutex_unlock(&g_m);
        if (!playing) { tv = pad = 0; if (g_open) set_ports(0); continue; }
        if (mask & SPK_TV) tv = 3 * 48000 / GRAIN;
        if (mask & SPK_PAD) pad = 3 * 48000 / GRAIN;
        int route = (tv ? SPK_TV : 0) | (pad ? SPK_PAD : 0);
        if (tv) tv--;
        if (pad) pad--;
        if (route != g_open) {
            set_ports(route);
            if (g_tv >= 0) sceAudioOutSetVolume(g_tv, 3, full);
            if (g_pad >= 0) sceAudioOutSetVolume(g_pad, 1, full);
        }
        for (int i = 0; i < GRAIN; i++) {
            st[2*i] = clip(m.tv[2*i]);
            st[2*i+1] = clip(m.tv[2*i+1]);
            mono[i] = clip(m.pad[i]);
        }
        if (g_pad >= 0) sceAudioOutOutput(g_pad, mono);
        if (g_tv >= 0) sceAudioOutOutput(g_tv, st);
        if (g_tv < 0 && g_pad < 0) {
            uint64_t elapsed = now_us() - start;
            if (elapsed < 5333) usleep(5333 - elapsed);
        }
    }
    set_ports(0);
    return arg;
}

static int rd_all(int fd, void *b, size_t n) {
    uint8_t *p = b;
    while (n) { ssize_t k = recv(fd, p, n, 0); if (k <= 0) return -1; p += k; n -= (size_t)k; }
    return 0;
}

static int g_listen;

static void *client(void *arg) {
    struct slot *slot = arg;
    struct stream *s = &slot->stream;
    int c = slot->fd;
    int16_t buf[4096 * 3];
    struct spk_hdr h;
    scePthreadSetprio(pthread_self(), 300);
    while (!atomic_load(&g_quit) && !rd_all(c, &h, sizeof h) && h.magic == SPK_MAGIC) {
        if (h.type == SPK_PCM || h.type == SPK_BUSES) {
            int buses = h.type == SPK_BUSES, bytes = buses ? 6 : 4;
            if ((buses && s->version < 8) || h.len % bytes) break;
            for (uint32_t left = h.len / bytes; left;) {
                int n = left < 4096 ? (int)left : 4096;
                if (rd_all(c, buf, n * bytes)) goto done;
                left -= n;
                pthread_mutex_lock(&g_m);
                while (s->route && RCAP - s->count < n && !atomic_load(&g_quit))
                    pthread_cond_wait(&g_room, &g_m);
                if (s->route) {
                    enqueue(s, buf, n, buses);
                    pthread_cond_signal(&g_data);
                }
                pthread_mutex_unlock(&g_m);
            }
            continue;
        }
        int reply = -1, stop = 0;
        pthread_mutex_lock(&g_m);
        switch (h.type) {
        case SPK_HELLO: reply = s->version = h.len >= SPK_VERSION ? SPK_VERSION : 7; break;
        case SPK_STAT: reply = s->count; break;
        case SPK_ROUTE:
            if (s->route != (int)(h.len & 3)) flush(s);
            s->route = h.len & 3;
            break;
        case SPK_VOL: s->vol = h.len > 32768 ? 32768 : h.len; break;
        case SPK_PADVOL: s->padvol = h.len > 32768 ? 32768 : h.len; break;
        case SPK_SYNC:
            if (s->sync != (int32_t)h.len) s->history = 0;
            s->sync = (int32_t)h.len;
            break;
        case SPK_FLUSH: flush(s); break;
        case SPK_QUIT:
            atomic_store(&g_quit, 1);
            shutdown(g_listen, SHUT_RDWR);
            pthread_cond_broadcast(&g_room);
            pthread_cond_signal(&g_data);
            stop = 1;
            break;
        default: stop = 1; break;
        }
        pthread_mutex_unlock(&g_m);
        if (stop || (reply >= 0 && send(c, &reply, 4, MSG_NOSIGNAL) != 4)) break;
    }
done:
    pthread_mutex_lock(&g_m);
    close(c);
    slot->used = 0;
    pthread_mutex_unlock(&g_m);
    return NULL;
}

int main(void) {
    int s = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons(SPK_PORT); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, CLIENTS)) {
        LOG("port %d busy: another copy runs, leaving\n", SPK_PORT);
        if (s >= 0) close(s);
        pthread_exit(NULL);
    }
    g_listen = s;
    LOG("version %d listening on %d\n", SPK_VERSION, SPK_PORT);
    pthread_t th;
    if (pthread_create(&th, NULL, audio, NULL)) { close(s); pthread_exit(NULL); }
    while (!atomic_load(&g_quit)) {
        int c = accept(s, NULL, NULL);
        if (c < 0) { if (!atomic_load(&g_quit)) usleep(100000); continue; }
        int rb = 65536; setsockopt(c, SOL_SOCKET, SO_RCVBUF, &rb, sizeof rb);
        struct timeval to = { 3, 0 }; setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &to, sizeof to);   // a client stuck mid-message is dropped
        pthread_mutex_lock(&g_m);
        int i = 0;
        while (i < CLIENTS && clients[i].used) i++;
        if (i == CLIENTS || atomic_load(&g_quit)) close(c);
        else {
            struct slot *slot = &clients[i];
            slot->fd = c;
            slot->used = 1;
            flush(&slot->stream);
            slot->stream.vol = 32768;
            slot->stream.padvol = -1;
            slot->stream.route = slot->stream.sync = slot->stream.version = slot->stream.buses = 0;
            pthread_t ct;
            if (pthread_create(&ct, NULL, client, slot)) { close(c); slot->used = 0; }
            else pthread_detach(ct);
        }
        pthread_mutex_unlock(&g_m);
    }
    pthread_mutex_lock(&g_m);
    for (int i = 0; i < CLIENTS; i++) if (clients[i].used) shutdown(clients[i].fd, SHUT_RDWR);
    close(s);
    pthread_mutex_unlock(&g_m);
    pthread_join(th, NULL);
    LOG("stopped\n");
    pthread_exit(NULL);
}
