// rng.c - random bytes for TLS and WebSocket masks, and the date certificates are checked at.
// PS5: libSceRandom (64 bytes a call), then arc4random_buf. PC: getrandom.
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "net.h"

#ifdef __PROSPERO__
int sceRandomGetRandomNumber(void *buf, size_t n);
int net_random(void *buf, size_t n) {
    uint8_t *p = buf;
    while (n) {
        size_t k = n < 64 ? n : 64;
        if (sceRandomGetRandomNumber(p, k) != 0) { arc4random_buf(p, n); return 0; }
        p += k; n -= k;
    }
    return 0;
}
#else
#include <sys/random.h>
int net_random(void *buf, size_t n) {
    uint8_t *p = buf;
    while (n) { ssize_t k = getrandom(p, n, 0); if (k <= 0) return -1; p += k; n -= (size_t)k; }
    return 0;
}
#endif

static int64_t g_test_time;
void net_test_time(int64_t t) { g_test_time = t; }
int64_t net_time_(void) { return g_test_time ? g_test_time : (int64_t)time(NULL); }
