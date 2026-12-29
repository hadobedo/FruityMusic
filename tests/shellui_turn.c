// The speaker service's start (src/spk/spk.c) against a fake ShellUI: one load at a time with FruitBasket's audiod
// (shellui_turn.h), none as the game closes or once a new one runs. usleep is a fake clock.
#include <assert.h>
#include <arpa/inet.h>
#include <sys/types.h>
#include <unistd.h>
static int port, turn_port;
static void tick(unsigned us);
#define usleep tick
#define SHELLUI_TURN_PORT turn_port
#include "../src/spk/proto.h"
#undef SPK_PORT
#define SPK_PORT port
#include "../src/spk/spk.c"
#undef usleep
const uint8_t spk_service_elf[1];
static double now, gone_at, back_at, free_at, traced_until; static int turn = -1, runs, held; static double ran_at;
static void tick(unsigned us) { now += us / 1e6; if (turn >= 0 && now >= free_at) { shellui_turn_leave(turn); turn = -1; } }
pid_t inj_find(const char *n) { return strcmp(n, "eboot.bin") ? 58 : now < gone_at || now >= back_at ? 90 : -1; }
int inj_traced(const char *n) { assert(!strcmp(n, "SceShellUI")); return now < traced_until; }
int inj_run(pid_t p, const uint8_t *e, void (*l)(const char *, ...)) { (void)p; (void)e; (void)l; runs++; ran_at = now;
    int t = shellui_turn_take(); held = t < 0; shellui_turn_leave(t); return -1; }
void pt_tvmute(int on) { (void)on; }
static void quiet(const char *f, ...) { (void)f; }
static void set(double gone, double back) { now = 0; gone_at = gone; back_at = back; free_at = traced_until = 0; runs = 0; }
static int freeport(int kind) {
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) }; socklen_t n = sizeof a;
    int s = socket(AF_INET, kind, 0); assert(s >= 0 && !bind(s, (void *)&a, n) && !getsockname(s, (void *)&a, &n)); close(s); return ntohs(a.sin_port); }
int main(void) {
    port = freeport(SOCK_STREAM); turn_port = freeport(SOCK_DGRAM);
    set(1, 1e9); spk_upgrade(quiet); assert(runs == 1 && held && ran_at >= 4 && ran_at < 5);    // 3 s after the game is gone
    int t = shellui_turn_take(); assert(t >= 0); shellui_turn_leave(t);                         // the turn let go
    set(1, 1e9); turn = shellui_turn_take(); free_at = 9; spk_upgrade(quiet); assert(runs == 1 && held && ran_at >= 9 && ran_at < 9.3);   // audiod first
    set(1, 1e9); traced_until = 8; spk_upgrade(quiet); assert(runs == 1 && ran_at >= 8 && ran_at < 8.3);    // an older audiod
    set(1, 1e9); turn = shellui_turn_take(); free_at = 1e9; spk_upgrade(quiet); assert(!runs && now < 15);  // never: given up
    shellui_turn_leave(turn); turn = -1;
    set(1, 2); spk_upgrade(quiet); assert(!runs && now < 3);                                    // a new game: at once
    set(1, 6); traced_until = 1e9; spk_upgrade(quiet); assert(!runs && now < 7);                // the same while waiting
    puts("one load into ShellUI at a time, none as the game closes: ok"); return 0;
}
