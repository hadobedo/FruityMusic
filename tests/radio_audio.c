// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/radio/pcm_history.h"
#include "../src/spk/copy_clock.h"

// (the car copy against the TV, 8 hours included: tests/copy_sync.c)
static void check_packets(double step) {
    static int16_t in[3000 * 2], a[3100 * 2], b[3100 * 2];
    for (int i = 0; i < 3000; i++) { in[2 * i] = (int16_t)(i - 1500); in[2 * i + 1] = (int16_t)(1500 - i); }
    struct copy_clock c;
    copy_clock_init(&c); c.step = step;
    long na = 0, nb = 0;
    for (int i = 0; i < 3000; i += COPY_IN) na += copy_clock_pcm(&c, in + 2 * i, COPY_IN, a + 2 * na);
    copy_clock_init(&c); c.step = step;
    for (int i = 0; i < 3000;) {
        int n = i % 411 + 1;
        if (n > 3000 - i) n = 3000 - i;
        nb += copy_clock_pcm(&c, in + 2 * i, n, b + 2 * nb);
        i += n;
    }
    assert(na == nb && fabs(na - 3000 / step) <= 1);
    for (long i = 0; i < 2 * na; i++) assert(abs(a[i] - b[i]) <= 1);
}

static void check_mute(uint32_t size, unsigned frame) {
    static struct pcm_history h;
    static uint8_t game[RING], pcm[RING], out[RING];
    const uint32_t block = size / 4;
    const uint64_t total = 8ull * 3600 * 48000 * frame;
    uint64_t played = 0, written = 0;
    int muted = 0;
    h.first = h.end = 0;
    // Keep 3 blocks queued. On a missed pass the decoder overwrites a just-played block
    // before the controller copies it. Periodically reuse the stream and its storage.
    for (unsigned tick = 0; played < total; tick++) {
        if (tick % 3079 == 0) { muted = 0; h.first = h.end = written = played; }
        uint64_t start = written;
        uint32_t advance = muted ? (tick % 79 == 0 ? 2 : 1) * block : 0;
        for (uint32_t i = 0; i < advance; i += block) assert(game[(played + i) % size] == 0);
        uint64_t read = played + advance;
        while (written - read < 3 * block) {
            uint8_t sample = (uint8_t)(written / block % 251 + 1);
            memset(pcm, sample, block);
            memcpy(game + written % size, pcm, block);
            pcm_remember(&h, written, pcm, block);
            written += block;
        }
        struct pcm_span span = pcm_mute_span(size, read % size, written % size, written - start, 0, muted);
        for (uint32_t i = 0; i < span.len; i += block) memset(game + (span.at + i) % size, 0, block);
        assert(span.len == written - (muted ? start : read));
        if (advance) {
            assert(pcm_recall(&h, played, out, advance) == advance);
            for (uint32_t i = 0; i < advance; i += block) {
                memset(pcm, (uint8_t)((played + i) / block % 251 + 1), block);
                assert(!memcmp(pcm, out + i, block));
            }
        }
        played = read;
        muted = 1;
    }
    assert(pcm_recall(&h, h.first - block, out, block) == 0 && !out[0]);
    struct pcm_span late = pcm_mute_span(size, 1024, block, block, 1024, 1);
    assert(late.at == 1024 && late.len == block - 1024);
    printf("8 hours of %s ring wraps and stream reuse passed\n", frame == 2 ? "mono" : "stereo");
}

// a stream filled again from its play position (handover.h): what played before it stays for the controller copy
static void check_patch(void) {
    static struct pcm_history h; static uint8_t a[4000], b[1000], o[4000];
    h.first = h.end = 0;
    memset(a, 1, sizeof a); pcm_remember(&h, 100, a, sizeof a);        // 100..4100
    memset(b, 2, sizeof b); pcm_patch(&h, 3000, b, sizeof b);          // 3000..4000 again
    assert(h.first == 100 && h.end == 4100);
    assert(pcm_recall(&h, 100, o, 4000) == 4000);
    for (int i = 0; i < 4000; i++) assert(o[i] == (i >= 2900 && i < 3900 ? 2 : 1));
    pcm_patch(&h, 4000, b, sizeof b);                                   // past the end: joined
    assert(h.first == 100 && h.end == 5000);
    pcm_patch(&h, 9000, b, sizeof b);                                   // a gap: starts over, as pcm_remember
    assert(h.first == 9000 && h.end == 10000);
    printf("history patch passed\n");
}

int main(void) {
    check_patch();
    check_packets(0.99);
    check_packets(1.01);
    check_mute(RING, 4);
    check_mute(RING / 2, 2);
    return 0;
}
