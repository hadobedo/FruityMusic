// HD Haptics tests, all offline: the real cave bytes (src/radio/hapcave.h) run on this PC against a fake grain and a
// fake import, and the real writer (src/radio/haptics.c) fills a fake game ring that the cave reads, grain by grain.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later.
//   haptics_test [hapcave.bin]   (the bin: nasm's build of src/radio/hapcave.s, compared with the template when given)
// Checks: pass-through (the game's grain bit for bit, the call's arguments and result untouched), the mix (bit for bit
// against a C model, never past -1..1, the game's own waveform kept), empty / stale / wrapped rings, bad attributes,
// the writer's sync (a sample lands in the grain that plays when it is due), off, underrun and resync.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "../src/radio/haptics.h"
#include "../src/radio/hapcave.h"
#include "../src/radio/hwave.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("  FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// ---- the fake game ----
static union { hap_hdr h; uint8_t b[HAP_BYTES]; } R __attribute__((aligned(64)));   // the ring in "game memory"
static float *ring_v(void) { return (float *)(R.b + HAP_HDR); }
static int hooked = 1;
uint64_t game_haptics_ring(void) { return hooked ? (uint64_t)(uintptr_t)&R : 0; }
int game_haptics_io(uint32_t off, void *buf, uint32_t n, int write) {
    if (!hooked || off + n > HAP_BYTES) return -1;
    if (write) memcpy(R.b + off, buf, n); else memcpy(buf, R.b + off, n);
    return 0;
}
int game_haptics_hook(int on) { (void)on; return 0; }
int game_haptics_dev(hap_dev *d) { memset(d, 0, sizeof *d); return -1; }
// vehicle only: where the game's vehicle radios are (test_vehicle scripts it)
static hap_vsense fake_vs = { .dist = -1, .fade = 1, .duck = -1 }; static int fake_vs_fail;
int game_haptics_vsense(int source, hap_vsense *s) { (void)source; *s = fake_vs; return fake_vs_fail ? -1 : 0; }
int game_native(uint64_t fn, int argc, const uint64_t *args, uint64_t ret[3]);   // (rumble.c's shake thread: never started)
int game_native(uint64_t fn, int argc, const uint64_t *args, uint64_t ret[3]) { (void)fn; (void)argc; (void)args; (void)ret; return -1; }

// the import the cave jumps to: records what it got
static struct { uint64_t port; void *attrs; uint32_t n; int calls; } got;
static int fake_setattr(uint64_t port, void *attrs, uint32_t n) { got.port = port; got.attrs = attrs; got.n = n; got.calls++; return 0x1234; }

struct attr { uint32_t id, pad; uint64_t value, size; };   // sceAudioOut2PortSetAttributes' {id, value pointer, size}
typedef int (*cave_fn)(uint64_t port, void *attrs, uint32_t n);
static cave_fn cave;
static float grain[2 * HAP_GRAIN];
static void *grain_ptr = grain;
static struct attr at[3];
static uint8_t fdev[0x3D170] __attribute__((aligned(16)));   // the game's audio device: its two pad ports
static void *fdevp = fdev;                                    // where the game keeps the pointer to it (DEVP)
static int run_cave(uint32_t n) {   // the game's call: attribute 0 = the PCM (a pointer to the grain pointer, size 8)
    at[0] = (struct attr){ 0, 0, (uint64_t)(uintptr_t)&grain_ptr, 8 };
    at[1] = (struct attr){ 8, 0, 0, 4 }; at[2] = (struct attr){ 8, 0, 0, 4 };
    got.calls = 0;
    int r = cave(0xABCD0001, at, n);
    CHECK(r == 0x1234 && got.calls == 1 && got.port == 0xABCD0001 && got.attrs == at && got.n == n, "the call's arguments or result changed");
    return r;
}
static float model(float g, float o) {   // the cave's mix in C, the same steps (no fused multiply-add: -ffp-contract=off)
    float y = (1.0f - fabsf(g)) * o + g;
    y = y < 1.0f ? y : 1.0f;
    return y > -1.0f ? y : -1.0f;
}
typedef struct { uint64_t s; } rng;
static float U(rng *r) { r->s = r->s * 6364136223846793005ULL + 1442695040888963407ULL; return (float)((r->s >> 40) * (1.0 / 16777216.0)); }

static void test_cave(const char *bin) {
    printf("cave\n");
    void *mem = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) { fails++; printf("  FAIL: no executable memory\n"); return; }
    uint8_t code[HAP_TPL_N];
    hap_code(code, (uint64_t)(uintptr_t)&R, (uint64_t)(uintptr_t)fake_setattr, (uint64_t)(uintptr_t)&fdevp);
    CHECK(hap_code_orig(code) == (uint64_t)(uintptr_t)fake_setattr, "hap_code_orig doesn't find the library function");
    { uint64_t hp = 0xABCD0001, sp = 0xABCD0002; memcpy(fdev + 0x3CF30, &hp, 8); memcpy(fdev + 0x3CF08, &sp, 8); }
    memcpy(mem, code, sizeof code);
    cave = (cave_fn)mem;
    if (bin) {
        FILE *f = fopen(bin, "rb"); uint8_t b[HAP_TPL_N + 16]; size_t n = f ? fread(b, 1, sizeof b, f) : 0;
        if (f) fclose(f);
        CHECK(n == HAP_TPL_N && !memcmp(b, HAP_TPL, HAP_TPL_N), "hapcave.h doesn't match hapcave.s (rebuild the template)");
        printf("  template = nasm's build of hapcave.s\n");
    }
    rng r = { 7 };
    float orig[2 * HAP_GRAIN];
    for (int i = 0; i < 2 * HAP_GRAIN; i++) grain[i] = orig[i] = 2 * U(&r) - 1;   // the game's grain: anything in -1..1
    grain[5] = orig[5] = -0.75f;

    // off: untouched, counted, the arguments as they came
    memset(&R, 0, sizeof R);
    run_cave(3);
    CHECK(!memcmp(grain, orig, sizeof grain), "off: the grain changed");
    CHECK(R.h.calls == 1 && R.h.mixed == 0 && R.h.port == 0xABCD0001 && R.h.pcm == (uint64_t)(uintptr_t)grain && R.h.nattr == 3, "off: counters");
    float pk; memcpy(&pk, &R.h.peak_bits, 4);
    float want_pk = 0; for (int i = 0; i < 2 * HAP_GRAIN; i++) want_pk = fmaxf(want_pk, fabsf(orig[i]));
    CHECK(pk == want_pk, "the game's peak %f, want %f", pk, want_pk);

    // on, nothing queued, and stale: untouched, the read position stays
    R.h.on = HAP_MAGIC; R.h.wpos = R.h.rpos = 100; R.h.wpos += HAP_GRAIN - 1;
    run_cave(1);
    CHECK(!memcmp(grain, orig, sizeof grain) && R.h.rpos == 100 && R.h.empty == 1, "too little queued: the grain changed or the ring moved");
    R.h.wpos = R.h.rpos + HAP_RING_N + 1;
    run_cave(1);
    CHECK(!memcmp(grain, orig, sizeof grain) && R.h.rpos == 100 && R.h.empty == 2, "stale ring: the grain changed or the ring moved");
    R.h.wpos = R.h.rpos - 1;   // (behind: the same as stale)
    run_cave(1);
    CHECK(!memcmp(grain, orig, sizeof grain) && R.h.empty == 3, "ring behind: the grain changed");

    // not a PCM attribute: untouched, counted
    R.h.wpos = R.h.rpos + HAP_GRAIN;
    run_cave(0);
    CHECK(!memcmp(grain, orig, sizeof grain) && R.h.bad == 1 && R.h.rpos == 100, "no attributes: touched");
    grain_ptr = NULL; run_cave(1); grain_ptr = grain;
    CHECK(!memcmp(grain, orig, sizeof grain) && R.h.bad == 2, "a null grain: touched");
    at[0].size = 4;
    { at[0] = (struct attr){ 0, 0, (uint64_t)(uintptr_t)&grain_ptr, 4 }; got.calls = 0; cave(0xABCD0001, at, 1); }
    CHECK(!memcmp(grain, orig, sizeof grain) && R.h.bad == 3 && got.calls == 1, "a size-4 attribute 0: touched");
    { at[0] = (struct attr){ 3, 0, (uint64_t)(uintptr_t)&grain_ptr, 8 }; got.calls = 0; cave(0xABCD0001, at, 1); }
    CHECK(!memcmp(grain, orig, sizeof grain) && R.h.bad == 4 && got.calls == 1, "another attribute first: touched");

    // a mix, across the end of the ring and of the 32-bit positions
    float *v = ring_v();
    for (int i = 0; i < HAP_RING_N; i++) v[i] = (2 * U(&r) - 1) * HWAVE_CAP_MAX;
    v[(0xFFFFFF80u + 5) % HAP_RING_N] = 0.5f;
    R.h.rpos = 0xFFFFFF80u; R.h.wpos = R.h.rpos + 2 * HAP_GRAIN;   // (wpos wraps past zero)
    uint32_t r0 = R.h.rpos;
    run_cave(3);
    int exact = 1, inside = 1, same_sign_kept = 1;
    for (int k = 0; k < HAP_GRAIN; k++) {
        float o = v[(r0 + k) % HAP_RING_N];
        for (int c = 0; c < 2; c++) {
            float g = orig[2 * k + c], y = grain[2 * k + c];
            if (y != model(g, o)) exact = 0;
            if (!(y >= -1 && y <= 1)) inside = 0;
            if (fabsf(g) == 1 && y != g) same_sign_kept = 0;
        }
    }
    CHECK(exact, "the mix differs from the model");
    CHECK(inside, "the mix went past -1..1");
    CHECK(same_sign_kept, "a full-scale game sample changed");
    CHECK(R.h.rpos == r0 + HAP_GRAIN && R.h.mixed == 1, "the read position: %x", R.h.rpos);
    CHECK(fabsf(grain[10] - model(orig[10], 0.5f)) < 1e-7f, "slot 5 (0.5 ours) mixed wrong");

    // the headroom rule: ours at the cap on a loud game grain never clips, and silence of ours is the game's grain exactly
    float worst = 0; long n = 0, changed = 0;
    for (int t = 0; t < 200; t++) {
        for (int i = 0; i < 2 * HAP_GRAIN; i++) grain[i] = orig[i] = (2 * U(&r) - 1) * (t % 2 ? 1.0f : 0.3f);
        for (int k = 0; k < HAP_GRAIN; k++) v[(R.h.rpos + k) % HAP_RING_N] = (t % 3 == 0) ? 0.0f : (U(&r) < 0.5f ? -HWAVE_CAP_MAX : HWAVE_CAP_MAX);
        int zero = t % 3 == 0;
        R.h.wpos = R.h.rpos + HAP_GRAIN;
        run_cave(1);
        for (int i = 0; i < 2 * HAP_GRAIN; i++) {
            worst = fmaxf(worst, fabsf(grain[i])); n++;
            if (zero && memcmp(&grain[i], &orig[i], 4)) changed++;
            if (!zero && grain[i] != model(orig[i], v[(R.h.rpos - HAP_GRAIN + i / 2) % HAP_RING_N])) changed++;
        }
    }
    CHECK(worst <= 1.0f, "a sample past full scale: %f", worst);
    CHECK(!changed, "%ld samples differ from the model (or ours at 0 changed the game's)", changed);
    printf("  %ld samples mixed, largest %.4f, the C model matched bit for bit\n", n, worst);

    // the game's waveform comes through: ours cut where it is loud, never the game's
    grain[0] = orig[0] = 0.9f; grain[1] = orig[1] = -0.95f;
    v[R.h.rpos % HAP_RING_N] = 0.5f; R.h.wpos = R.h.rpos + HAP_GRAIN;
    run_cave(1);
    CHECK(fabsf(grain[0] - 0.95f) < 1e-6f && fabsf(grain[1] - -0.925f) < 1e-6f, "headroom: %f %f", grain[0], grain[1]);

    // any other port (the main mix, objects), and no device yet: straight through, nothing counted or touched
    {
        uint32_t c0 = R.h.calls, b0 = R.h.bad; R.h.wpos = R.h.rpos + HAP_GRAIN;
        at[0] = (struct attr){ 0, 0, (uint64_t)(uintptr_t)&grain_ptr, 8 }; got.calls = 0;
        int rv = cave(7, at, 1);
        CHECK(rv == 0x1234 && got.calls == 1 && got.port == 7 && R.h.calls == c0 && R.h.bad == b0, "another port: not straight through");
        fdevp = NULL; got.calls = 0; rv = cave(0xABCD0001, at, 1); fdevp = fdev;
        CHECK(rv == 0x1234 && got.calls == 1 && R.h.calls == c0, "no device: not straight through");
    }

    // the controller speaker: its port's call comes first in the pass, then the haptics' (one read position for both)
    {
        static float spk[HAP_GRAIN], sorig[HAP_GRAIN];
        static void *spk_ptr = spk;
        float *sv = (float *)(R.b + HAP_SPK), *hv = ring_v();
        struct attr sa = { 0, 0, (uint64_t)(uintptr_t)&spk_ptr, 8 };
        #define SPK_CALL() do { got.calls = 0; int rv_ = cave(0xABCD0002, &sa, 1); \
            CHECK(rv_ == 0x1234 && got.calls == 1 && got.port == 0xABCD0002 && got.attrs == &sa, "speaker: the call changed"); } while (0)
        for (int i = 0; i < HAP_GRAIN; i++) { spk[i] = sorig[i] = (2 * U(&r) - 1) * 0.5f; sv[(R.h.rpos + i) % HAP_RING_N] = (2 * U(&r) - 1); }
        for (int i = 0; i < 2 * HAP_GRAIN; i++) grain[i] = orig[i] = 0.1f;
        // off: untouched
        R.h.on = 0; R.h.spk_on = 0; R.h.wpos = R.h.rpos + HAP_GRAIN;
        SPK_CALL();
        CHECK(!memcmp(spk, sorig, sizeof spk) && R.h.spk_calls == 0, "speaker off: touched");
        // the speaker only (the haptics off): the speaker's grain mixed, then the haptics call moves the read position on
        R.h.spk_on = HAP_SPK_MAGIC;
        uint32_t r0 = R.h.rpos, m0 = R.h.mixed;
        SPK_CALL();
        int ok = 1;
        for (int i = 0; i < HAP_GRAIN; i++) if (spk[i] != model(sorig[i], sv[(r0 + i) % HAP_RING_N])) ok = 0;
        CHECK(ok, "speaker: the speaker's grain differs from the model");
        CHECK(R.h.rpos == r0 && R.h.pending == 1 && R.h.spk_mixed == 1 && R.h.spk_calls == 1, "speaker: moved on before the haptics");
        run_cave(1);
        CHECK(!memcmp(grain, orig, sizeof grain) && R.h.mixed == m0, "speaker only: the haptics' grain was touched");
        CHECK(R.h.rpos == r0 + HAP_GRAIN && R.h.pending == 0, "speaker only: the read position (%x)", R.h.rpos);
        // both: the same grain of the ring for the two
        for (int i = 0; i < HAP_GRAIN; i++) { spk[i] = sorig[i] = 0; hv[(R.h.rpos + i) % HAP_RING_N] = 0.25f; sv[(R.h.rpos + i) % HAP_RING_N] = 0.5f; }
        R.h.on = HAP_MAGIC; R.h.wpos = R.h.rpos + HAP_GRAIN; r0 = R.h.rpos;
        SPK_CALL(); run_cave(1);
        CHECK(R.h.rpos == r0 + HAP_GRAIN && spk[7] == 0.5f && fabsf(grain[14] - model(0.1f, 0.25f)) < 1e-7f, "both: one read position, both mixed");
        // a pass with no haptics call (no haptics port): the next speaker call moves on first
        for (int i = 0; i < 2 * HAP_GRAIN; i++) sv[(R.h.rpos + i) % HAP_RING_N] = i < HAP_GRAIN ? 0.2f : 0.4f;
        R.h.wpos = R.h.rpos + 2 * HAP_GRAIN; r0 = R.h.rpos;
        memset(spk, 0, sizeof spk); SPK_CALL();
        memset(spk, 0, sizeof spk); SPK_CALL();
        CHECK(R.h.rpos == r0 + HAP_GRAIN && spk[3] == 0.4f && R.h.pending == 1, "no haptics call: the speaker didn't move on (%x, %f)", R.h.rpos - r0, spk[3]);
        // too little queued: untouched, counted
        R.h.pending = 0; R.h.wpos = R.h.rpos + HAP_GRAIN - 1; uint32_t e0 = R.h.spk_empty; spk[0] = 0.3f;
        SPK_CALL();
        CHECK(spk[0] == 0.3f && R.h.spk_empty == e0 + 1 && R.h.pending == 0, "speaker, too little queued: touched");
        // not a PCM attribute: counted
        sa.size = 4; uint32_t sb0 = R.h.spk_bad; SPK_CALL(); sa.size = 8;
        CHECK(R.h.spk_bad == sb0 + 1, "speaker, not PCM: not counted");
        #undef SPK_CALL
        R.h.spk_on = 0; R.h.on = 0; R.h.pending = 0;
        printf("  controller speaker: mixed at the haptics' read position, in the same pass\n");
    }
    // (kept mapped: the writer test runs the cave too)
}

// ---- the writer's timed queue ----
static void test_queue(void) {
    printf("timed queue\n");
    static float s[4800], out[4800];
    for (int i = 0; i < 4800; i++) s[i] = (float)(i + 1);
    haptics_reset_queue();
    haptics_push(s, 10.0, 4800);                      // due from t = 10 s
    int k = haptics_take(10.0, out, 4800);
    int inorder = 1; for (int i = 0; i < 4800; i++) if (out[i] != s[i]) inorder = 0;
    CHECK(k == 4800 && inorder, "on time: %d taken", k);

    haptics_reset_queue();
    haptics_push(s, 10.0005, 480);                    // half a millisecond early (within HAP_EARLY): at once, back to back
    k = haptics_take(10.0, out, 480);
    CHECK(k == 480 && out[0] == 1 && out[479] == 480, "0.5 ms early: %d, %g", k, out[0]);

    haptics_reset_queue();
    haptics_push(s, 10.030, 480);                     // 30 ms early: zeros until it's within 1 ms
    k = haptics_take(10.0, out, 2400);
    int first = -1; for (int i = 0; i < 2400; i++) if (out[i] != 0) { first = i; break; }
    CHECK(k == 480 && first == 1392, "30 ms early: starts at %d (want 1392 = 29 ms)", first);

    haptics_reset_queue();
    haptics_push(s, 9.80, 4800);                      // 200 ms late: the first 50 ms worth dropped, the rest late
    k = haptics_take(10.0, out, 100);
    CHECK(k == 100 && fabsf(out[0] - (float)(2400 + 1)) <= 1, "200 ms late: starts with %g (want 2401)", out[0]);

    haptics_reset_queue();
    k = haptics_take(10.0, out, 256);
    int z = 1; for (int i = 0; i < 256; i++) if (out[i] != 0) z = 0;
    CHECK(k == 0 && z, "empty: zeros");
}

// ---- the writer and the cave together, a grain at a time ----
static double sim_now;
static void game_grain(float *gg, int t) { for (int i = 0; i < HAP_GRAIN; i++) gg[2 * i] = gg[2 * i + 1] = 0.25f * sinf(0.05f * (t * HAP_GRAIN + i)); }
// The TV plays the game's sound late (the controller delay setting): with a 220 ms TV delay every pulse should reach
// the actuators 220 ms after it's due, within 1 ms, so the kicks land when you hear them on the TV
static void test_tv_delay(void) {
    printf("TV delay\n");
    memset(&R, 0, sizeof R);
    R.h.rpos = R.h.wpos = 0; R.h.on = 0;
    hooked = 1;
    haptics_set(1, 60); haptics_active(HAPTICS_LIBRARY); haptics_sync(0); haptics_feel(0); haptics_tv_delay(220); haptics_reset_queue();
    static float s[48000];
    memset(s, 0, sizeof s);
    for (int p = 0; p < 10; p++) for (int i = 0; i < 48; i++) s[p * 4800 + i] = 0.3f;
    float base[2 * HAP_GRAIN];
    int pushed = 0, pulses = 0, early_late = 0, in_pulse = 0; double worst_off = 0;
    for (int g = 0; g < 600; g++) {
        double t = 0.9 + g * (HAP_GRAIN / 48000.0);
        sim_now = t - 0.010;
        while (pushed < 10 && sim_now >= 1.0 + pushed * 0.1 - 0.15) { haptics_push(s + pushed * 4800, 1.0 + pushed * 0.1, 4800); pushed++; }
        haptics_pump(sim_now); haptics_pump(sim_now + 0.002);
        game_grain(grain, g); memcpy(base, grain, sizeof base);
        run_cave(1);
        for (int i = 0; i < HAP_GRAIN; i++) {
            float d = grain[2 * i] - base[2 * i];
            if (fabsf(d) > 0.1f) {
                double when = t + i / 48000.0 - 0.220, due = 1.0 + floor((when - 1.0) / 0.1 + 0.5) * 0.1;
                double off = when - due; if (fabs(off) > worst_off) worst_off = fabs(off);
                if (!in_pulse) pulses++;
                in_pulse = 1;
                if (fabs(off) > 0.0011) early_late++;
            } else in_pulse = 0;
        }
    }
    printf("  %d pulses found, worst %.1f ms from due + 220 ms\n", pulses, worst_off * 1000);
    CHECK(pulses == 10, "TV delay: pulses landed: %d (want 10)", pulses);
    CHECK(!early_late, "TV delay: %d pulse samples more than 1 ms off", early_late);
    haptics_tv_delay(0);
    haptics_set(0, 60); haptics_pump(sim_now);
}

// The controller speaker through the game: your music handed over in 10 ms chunks whose times are a few ms off, the
// writer looking at odd moments. What reaches the speaker must be the music in order, nothing dropped or filled in
// (that was a crackle), also when Haptics timing changes; the haptics haptics_feel ms ahead of it.
static void test_speaker_stream(void) {
    printf("controller speaker stream\n");
    memset(&R, 0, sizeof R);
    hooked = 1;
    haptics_set(1, 100); haptics_active(HAPTICS_LIBRARY); haptics_sync(0); haptics_feel(20); haptics_tv_delay(0); haptics_lead(150, 250);
    haptics_padspk(1); haptics_padspk_gain(1); haptics_flush();
    static int16_t pcm[480 * 2];
    static float spk[HAP_GRAIN], out[48000 * 3]; static void *spk_ptr = spk;
    struct attr sa = { 0, 0, (uint64_t)(uintptr_t)&spk_ptr, 8 };
    rng r = { 99 };
    long fed = 0, got_n = 0;
    double t0 = 2.0;
    for (int g = 0; g < 500; g++) {
        if (g == 300) haptics_feel(50);   // (Haptics timing changed mid-song: the haptics move, the speaker doesn't)
        double t = t0 + g * (HAP_GRAIN / 48000.0);
        while (fed * (1 / 48000.0) < t - t0 + 0.2) {   // a chunk handed over 150 ms (the car lead) before it's heard
            for (int i = 0; i < 480; i++) { double x = 0.25 * sin(2 * M_PI * 440 * (fed + i) / 48000.0); pcm[2 * i] = pcm[2 * i + 1] = (int16_t)(x * 32767); }
            double when = t0 - 0.150 + fed / 48000.0 + (U(&r) - 0.5) * 0.008;   // (+-4 ms)
            haptics_feed_at(0, pcm, 480, when); fed += 480;
        }
        double now = t - 0.010 - U(&r) * 0.004;
        haptics_pump(now); haptics_pump(now + 0.002 + U(&r) * 0.002);
        memset(spk, 0, sizeof spk);
        got.calls = 0; cave(0xABCD0002, &sa, 1);
        game_grain(grain, g); run_cave(1);
        if (g >= 100) { memcpy(out + got_n, spk, sizeof spk); got_n += HAP_GRAIN; }   // (after a settle)
    }
    int jumps = 0, zeros = 0; float worst = 0;
    for (long i = 1; i < got_n; i++) {
        float d = fabsf(out[i] - out[i - 1]); if (d > worst) worst = d;
        if (d > 0.03f) jumps++;                                    // (a 440 Hz tone at 0.25 moves 0.0144 a sample at most)
        if (out[i] == 0 && out[i - 1] == 0) zeros++;
    }
    char st[900]; haptics_stats(st, sizeof st);
    const char *nud = strstr(st, "nudged ");
    printf("  %ld samples, largest step %.4f, jumps %d, filled %d; %.24s\n", got_n, worst, jumps, zeros, nud ? nud : "?");
    CHECK(got_n > 40000 && !jumps && !zeros, "the speaker's music has %d jumps and %d filled samples", jumps, zeros);
    haptics_padspk(0); haptics_feel(20); haptics_set(0, 60); haptics_pump(sim_now); haptics_flush();
}

// Your music timed by the mixer's clock (path 3): due when the game takes its first frame, no lead added (path 0 is
// "handed over now, heard lead ms later"); output j is input j - HWAVE_DELAY's, as on every path
static double first_due(int path, double when) {
    static int16_t pcm[9600 * 2];
    for (int i = 0; i < 9600; i++) pcm[2 * i] = pcm[2 * i + 1] = (int16_t)(8000 * sin(2 * M_PI * 60 * i / 48000.0));
    haptics_flush();
    haptics_feed_at(path, pcm, 9600, when);
    float o;
    for (double t = when - 1.0; t < when + 1.0; t += 1 / 48000.0) if (haptics_take(t, &o, 1)) return t;
    return -1;
}
static void test_mixer_clock(void) {
    printf("your music on the mixer's clock\n");
    haptics_set(1, 60); haptics_active(HAPTICS_LIBRARY); haptics_lead(150, 250);
    double a = first_due(3, 5.0), b = first_due(0, 5.0 - 0.150), want = 5.0 - HWAVE_DELAY / 48000.0;
    printf("  first sample taken at %.4f s (path 3), %.4f s (path 0 handed over 150 ms before); due %.4f\n", a, b, want);
    CHECK(fabs(a - b) < 1e-6, "path 3 vs path 0 + lead: %.6f vs %.6f", a, b);
    CHECK(fabs(a - want) < 0.002, "path 3: the first sample at %.4f, due %.4f", a, want);
    haptics_set(0, 60); haptics_flush();
}

static void test_writer(void) {
    printf("writer + cave\n");
    memset(&R, 0, sizeof R);
    R.h.rpos = R.h.wpos = 0xDEAD0000u; R.h.on = 0;    // (an earlier run's positions)
    hooked = 1;
    haptics_set(1, 60);
    haptics_active(HAPTICS_LIBRARY);
    haptics_sync(0); haptics_feel(0);
    haptics_reset_queue();
    // a click train: one 1 ms pulse of 0.3 every 100 ms, due from t = 1.0
    static float s[48000];
    memset(s, 0, sizeof s);
    for (int p = 0; p < 10; p++) for (int i = 0; i < 48; i++) s[p * 4800 + i] = 0.3f;
    float base[2 * HAP_GRAIN];
    int pushed = 0;
    long mixed_frames = 0; int pulses = 0, early_late = 0, untouched_bad = 0, in_pulse = 0; double worst_off = 0;
    for (int g = 0; g < 500; g++) {
        double t = 0.9 + g * (HAP_GRAIN / 48000.0);   // this grain goes out at t (the cave runs as the game submits)
        sim_now = t - 0.010;                          // (the writer topped up a bit before, and the output takes 10 ms)
        while (pushed < 10 && sim_now >= 1.0 + pushed * 0.1 - 0.15) {   // handed over 150 ms ahead, 100 ms at a time
            haptics_push(s + pushed * 4800, 1.0 + pushed * 0.1, 4800); pushed++; }
        haptics_pump(sim_now); haptics_pump(sim_now + 0.002);
        game_grain(grain, g); memcpy(base, grain, sizeof base);
        uint32_t m0 = R.h.mixed;
        run_cave(1);
        if (R.h.mixed != m0) mixed_frames += HAP_GRAIN;
        for (int i = 0; i < HAP_GRAIN; i++) {
            float d = grain[2 * i] - base[2 * i];
            if (fabsf(d) > 0.1f) {   // a pulse sample of ours: where it should be
                double when = t + i / 48000.0, due = 1.0 + floor((when - 1.0) / 0.1 + 0.5) * 0.1;
                double off = when - due; if (fabs(off) > worst_off) worst_off = fabs(off);
                if (!in_pulse) pulses++;
                in_pulse = 1;
                if (fabs(off) > 0.0011) early_late++;
            }
            else in_pulse = 0;
            if (fabsf(d) <= 0.1f && fabsf(d) > 1e-6f) untouched_bad++;
        }
    }
    printf("  %d pulses found, worst %.1f ms from due, %ld frames mixed\n", pulses, worst_off * 1000, mixed_frames);
    CHECK(R.h.on == HAP_MAGIC, "the ring isn't on");
    CHECK(pulses == 10, "pulses landed: %d (want 10)", pulses);
    CHECK(!early_late, "%d pulse samples more than 1 ms off", early_late);
    CHECK(!untouched_bad, "%d samples changed that ours left at 0", untouched_bad);

    // off: the writer turns the ring off, the game's grains go out untouched
    haptics_set(0, 60);
    haptics_pump(sim_now);
    game_grain(grain, 0); memcpy(base, grain, sizeof base);
    run_cave(1);
    CHECK(R.h.on == 0 && !memcmp(grain, base, sizeof base), "off: ring %x, grain touched", R.h.on);

    // underrun: on, but the writer stops (FruityMusic gone): the ring drains, then untouched
    haptics_set(1, 60); haptics_active(HAPTICS_LIBRARY);
    haptics_push(s, sim_now, 4800);
    haptics_pump(sim_now);
    int touched_after = 0;
    for (int g = 0; g < 10; g++) {
        game_grain(grain, g); memcpy(base, grain, sizeof base);
        uint32_t m0 = R.h.mixed;
        run_cave(1);
        if (g >= HAP_TARGET / HAP_GRAIN && (R.h.mixed != m0 || memcmp(grain, base, sizeof base))) touched_after++;
    }
    CHECK(!touched_after, "after the ring drained, %d grains were touched", touched_after);

    // stale positions (another run's, or garbage): the writer starts again at the cave's read position
    R.h.wpos = R.h.rpos + 99999;
    haptics_pump(sim_now);
    CHECK(R.h.wpos - R.h.rpos == HAP_TARGET, "after a resync %u queued (want %d)", R.h.wpos - R.h.rpos, HAP_TARGET);

    // not active (paused, a menu): off again
    haptics_active(HAPTICS_OFF);
    haptics_pump(sim_now);
    CHECK(R.h.on == 0, "not active: the ring stays on");

    // bad samples never reach the game: NaN and huge values are cleaned to finite, at most the waveform's cap
    haptics_active(HAPTICS_LIBRARY); haptics_reset_queue();
    float bad[HAP_TARGET];
    for (int i = 0; i < HAP_TARGET; i++) bad[i] = i % 3 == 0 ? NAN : i % 3 == 1 ? 1e30f : -7.0f;
    R.h.wpos = R.h.rpos;   // (nothing queued)
    haptics_push(bad, sim_now + 0.010, HAP_TARGET);
    haptics_pump(sim_now);
    int clean = 1;
    for (int i = 0; i < HAP_TARGET; i++) { float x = ring_v()[(R.h.rpos + i) % HAP_RING_N]; if (!(x >= -HWAVE_CAP_MAX && x <= HWAVE_CAP_MAX)) clean = 0; }
    CHECK(clean, "a bad sample reached the ring");

    // not hooked: the writer does nothing
    hooked = 0;
    CHECK(haptics_pump(sim_now) == -1, "no ring: the writer should wait");
    hooked = 1;
    haptics_set(0, 60); haptics_active(HAPTICS_OFF);
}

// ---- the generator through the feed: queued on time, under the strength's cap ----
static double mono_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void test_feed(void) {
    printf("feed\n");
    static int16_t pcm[48000 * 2];
    for (int i = 0; i < 48000; i++) {   // 120 bpm kicks (pitch falling to 50 Hz, 150 ms) over a held 55 Hz bass
        int b = i % 24000; float e = b < 7200 ? expf(-b / 2400.0f) : 0;
        float x = 20000 * e * sinf(2 * (float)M_PI * (50 + 60 * expf(-b / 1200.0f)) * b / 48000.0f) + 4000 * sinf(2 * (float)M_PI * 55 * i / 48000.0f);
        pcm[2 * i] = pcm[2 * i + 1] = (int16_t)x;
    }
    static float out[48000];
    for (int pass = 0; pass < 2; pass++) {
        int strength = pass ? 30 : 100;
        float cap = HWAVE_CAP_MAX * strength / 100.0f;
        haptics_set(0, 60); haptics_active(HAPTICS_OFF); haptics_reset_queue();
        haptics_set(1, strength); haptics_active(HAPTICS_LIBRARY); haptics_lead(0, 0);
        int k = 0;
        for (int h = 0; h < 2; h++) {   // (half a second at a time: the queue holds 680 ms)
            double t0 = mono_now();
            haptics_feed(0, pcm + h * 48000, 24000);
            haptics_feed(2, pcm + h * 48000, 24000);   // (game station audio while the source is your music: ignored)
            k += haptics_take(t0 - HWAVE_DELAY / 48000.0, out + h * 24000, 24000);
        }
        float pk = 0; int finite = 1;
        for (int i = 0; i < 48000; i++) { if (!isfinite(out[i])) finite = 0; pk = fmaxf(pk, fabsf(out[i])); }
        printf("  strength %d%%: %d samples on time, peak %.3f (cap %.2f)\n", strength, k, pk, cap);
        CHECK(k >= 47900, "only %d of 48000 samples came out on time", k);
        CHECK(finite && pk <= cap + 1e-6f && pk > 0.3f * cap, "peak %f with cap %f", pk, cap);
    }
    char st[512]; haptics_stats(st, sizeof st);
    CHECK(strstr(st, "fed 96000 frames") != NULL, "fed: %s", st);   // (2 x 48000 library; the station audio ignored)
    haptics_set(0, 60); haptics_active(HAPTICS_OFF);
    haptics_feed(0, pcm, 48000);
    haptics_stats(st, sizeof st);
    CHECK(strstr(st, "fed 96000 frames") != NULL, "fed while off: %s", st);
    printf("  %s\n", st);
}

// Vehicle only: the gain for what the game reports (in a vehicle, on foot near and far, nothing), its ramp, and the
// writer: off leaves every sample exactly as before, on scales what goes into the ring and never steps.
static float vg(int in_car, float dist, float fade, float duck) {
    hap_vsense s = { .in_car = in_car, .dist = dist, .fade = fade, .duck = duck };
    return haptics_vgain(&s);
}
static void test_vehicle(void) {
    printf("vehicle only\n");
    // the gain
    CHECK(vg(1, -1, 1, -1) == 1.0f, "in a vehicle, radio on: %f", vg(1, -1, 1, -1));
    CHECK(fabsf(vg(1, -1, 1, 0.5f) - 0.5f) < 1e-6f, "in a vehicle, the game's radio level 0.5: %f", vg(1, -1, 1, 0.5f));
    CHECK(fabsf(vg(1, -1, 0.25f, -1) - 0.25f) < 1e-6f, "in a vehicle, the radio fading in: %f", vg(1, -1, 0.25f, -1));
    CHECK(vg(1, -1, 1, 3.0f) == 1.0f && vg(1, -1, 7.0f, -1) == 1.0f, "levels past 1 must not boost");
    CHECK(vg(0, -1, 1, 1) == 0, "no vehicle radio: %f", vg(0, -1, 1, 1));
    CHECK(vg(0, 1.0f, 1, -1) == 1.0f && vg(0, HAP_V_NEAR, 1, -1) == 1.0f, "on foot beside the car: full");
    CHECK(fabsf(vg(0, 5.0f, 1, -1) - 0.5f) < 1e-6f, "on foot at 5 m: %f (-6 dB per doubling)", vg(0, 5.0f, 1, -1));
    CHECK(fabsf(vg(0, 10.0f, 1, -1) - 0.25f) < 1e-6f, "on foot at 10 m: %f", vg(0, 10.0f, 1, -1));
    CHECK(vg(0, 18.0f, 1, -1) > 0 && vg(0, 18.0f, 1, -1) < 0.05f, "on foot at 18 m: %f (nearly gone)", vg(0, 18.0f, 1, -1));
    CHECK(vg(0, HAP_V_FAR, 1, -1) == 0 && vg(0, 50.0f, 1, -1) == 0, "out of range: off");
    CHECK(vg(0, NAN, 1, -1) == 0 && vg(0, 5.0f, NAN, NAN) == vg(0, 5.0f, 1, -1), "NaN from the game");
    CHECK(fabsf(vg(0, 5.0f, 1, 0.5f) - 0.25f) < 1e-6f, "on foot at 5 m with the game's level 0.5: %f", vg(0, 5.0f, 1, 0.5f));
    float last = 2; int mono = 1, jump = 0;
    for (float d = 0; d < 25; d += 0.01f) {   // (fades smoothly: never up with distance, no steps)
        float g = vg(0, d, 1, -1);
        if (g > last + 1e-6f) mono = 0;
        if (last <= 1 && fabsf(g - last) > 0.01f) jump = 1;
        last = g;
    }
    CHECK(mono && !jump, "the rolloff isn't smooth and falling (monotonic %d, step %d)", mono, jump);
    printf("  gain: in a vehicle 1, on foot 2.5 m %.2f, 5 m %.2f, 10 m %.2f, 15 m %.3f, 20 m %.2f\n",
           vg(0, 2.5f, 1, -1), vg(0, 5, 1, -1), vg(0, 10, 1, -1), vg(0, 15, 1, -1), vg(0, 20, 1, -1));

    // the ramp: 1 -> 0 over HAP_V_RAMP, never more than one step per sample; at 1 the samples are untouched
    static float v[12000];
    for (int i = 0; i < 12000; i++) v[i] = 0.3f * sinf(i * 0.01f) + 0.01f;
    float before = v[123], cur = haptics_ramp(1, 1, v, 12000);
    CHECK(cur == 1 && v[123] == before, "gain 1 changed a sample");
    for (int i = 0; i < 12000; i++) v[i] = 1;
    cur = haptics_ramp(1, 0, v, 12000);
    int at = -1; float worst = 0;
    for (int i = 0; i < 12000; i++) { if (at < 0 && v[i] == 0) at = i; if (i) worst = fmaxf(worst, fabsf(v[i] - v[i - 1])); }
    printf("  ramp: 1 -> 0 in %.0f ms, biggest step %.5f\n", at / 48.0, worst);
    CHECK(cur == 0 && at >= (int)(0.1 * 48000) && at <= (int)(0.2 * 48000), "1 -> 0 took %d samples (want 100..200 ms)", at);
    CHECK(worst <= 1.0f / (HAP_V_RAMP * 48000) + 1e-6f, "a step of %f", worst);

    // the writer: a steady 0.2 in (handed over 100 ms ahead), the ring's samples out, a grain at a time (the cave's
    // reads moved on by hand)
    memset(&R, 0, sizeof R); hooked = 1;
    haptics_set(1, 60); haptics_active(HAPTICS_LIBRARY); haptics_sync(0); haptics_reset_queue();
    static float in[HAP_GRAIN]; for (int i = 0; i < HAP_GRAIN; i++) in[i] = 0.2f;
    const double t0 = 10.0; int g = 0, pushed = 0; float prev = 0, step = 0;   // (the biggest step between samples written)
#define GRAINS(n) for (int e = g + (n); g < e; g++) { double now = t0 + g * HAP_GRAIN / 48000.0; \
        while (t0 + pushed * HAP_GRAIN / 48000.0 < now + 0.1) { haptics_push(in, t0 + pushed * HAP_GRAIN / 48000.0, HAP_GRAIN); pushed++; } \
        uint32_t w_ = R.h.wpos; haptics_pump(now); R.h.rpos += HAP_GRAIN; \
        for (uint32_t p = w_; p != R.h.wpos; p++) { float x = ring_v()[p % HAP_RING_N]; step = fmaxf(step, fabsf(x - prev)); prev = x; } }
#define LAST() ring_v()[(R.h.wpos - 1) % HAP_RING_N]
    // off: today's output, bit for bit
    haptics_vehicle(0);
    GRAINS(8);
    uint32_t w0 = R.h.wpos; int exact = 1;
    GRAINS(40);
    for (uint32_t p = w0; p != R.h.wpos; p++)
        if (ring_v()[p % HAP_RING_N] != 0.2f) { printf("  off: slot %u holds %f\n", p - w0, ring_v()[p % HAP_RING_N]); exact = 0; break; }
    CHECK(exact, "vehicle only off changed what goes into the ring");
    // on, the game says on foot 10 m away: ramps to 0.25 of it, never in a step (and the recorder keeps it all)
    char rdir[256], rmsg[160];
    snprintf(rdir, sizeof rdir, "%s/hapXXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : ".");
    CHECK(mkdtemp(rdir) != NULL, "no temp dir for the recorder");
    CHECK(haptics_rec(60, rdir, rmsg, sizeof rmsg) == 0, "recorder: %s", rmsg);
    haptics_vehicle(1);
    fake_vs = (hap_vsense){ .dist = 10, .fade = 1, .duck = -1, .cars = 1 }; fake_vs_fail = 0;
    haptics_tick(100.0, 1);   // (hooks in: the fake hook)
    haptics_tick(100.1, 1);
    char st[700]; haptics_stats(st, sizeof st);
    CHECK(strstr(st, "vehicle only: gain 0.25 (on foot, vehicle radio at 10.0 m)") != NULL, "stats: %s", st);
    step = 0;
    GRAINS(60);
    printf("  writer: on foot 10 m: the ring went from 0.200 to %.3f, biggest step %.5f\n", prev, step);
    CHECK(fabsf(prev - 0.05f) < 1e-4f, "at 10 m the ring holds %f (want 0.05)", prev);
    {   // the recording: its last block is what the ring got, and a 'V' record says 10 m on foot
        haptics_rec(0, rdir, rmsg, sizeof rmsg); haptics_tick(100.1, 1);   // (the same time: only the recorder runs)
        char fn[300]; snprintf(fn, sizeof fn, "%s/haprec1.bin", rdir);
        FILE *f = fopen(fn, "rb"); char mg[8] = { 0 }; int blocks = 0, vs10 = 0; int16_t lastv = 0;
        CHECK(f && fread(mg, 8, 1, f) == 1 && !memcmp(mg, "HAPREC1", 8), "recording %s: no header", fn);
        for (int c; f && (c = fgetc(f)) != EOF; ) {
            double t; uint32_t n; float gain, v4[4]; int32_t car; int16_t smp[4096];
            if (c == 'T') { double r2[2]; if (fread(r2, 8, 2, f) != 2) break; }
            else if (c == 'W') { if (fread(&t, 8, 1, f) != 1 || fread(&n, 4, 1, f) != 1 || fread(&gain, 4, 1, f) != 1 || n > 4096 || fread(smp, 2, n, f) != n) break;
                                 blocks++; if (n) lastv = smp[n - 1]; }
            else if (c == 'V') { if (fread(&t, 8, 1, f) != 1 || fread(&car, 4, 1, f) != 1 || fread(v4, 4, 4, f) != 4) break;
                                 if (!car && fabsf(v4[0] - 10) < 1e-3f) vs10++; }
            else { CHECK(0, "recording: a record of type %d", c); break; }
        }
        if (f) fclose(f);
        printf("  recorder: %d blocks, last sample %d (want %d), %d on-foot-at-10 m records\n", blocks, lastv, (int)(0.05f * 32767), vs10);
        CHECK(blocks >= 60 && abs(lastv - (int)(0.05f * 32767)) <= 1 && vs10 >= 1, "recording: %d blocks, last %d, %d V", blocks, lastv, vs10);
        remove(fn); rmdir(rdir);
    }
    CHECK(step <= 0.2f / (HAP_V_RAMP * 48000) + 1e-6f, "a step of %f", step);
    // no vehicle radio: fades to silence; the game unreadable: the same
    fake_vs = (hap_vsense){ .dist = -1, .fade = 1, .duck = -1 };
    haptics_tick(100.2, 1);
    GRAINS(60);
    CHECK(LAST() == 0, "no vehicle radio: %f", LAST());
    fake_vs_fail = 1; fake_vs = (hap_vsense){ .in_car = 1, .fade = 1, .duck = -1 };
    haptics_tick(100.3, 1); haptics_stats(st, sizeof st);
    CHECK(strstr(st, "vehicle only: gain 0.00") != NULL, "game unreadable: %s", st);
    // in a vehicle again: back up to full; then vehicle only off: full on foot too
    fake_vs_fail = 0;
    haptics_tick(100.4, 1);
    GRAINS(60);
    CHECK(LAST() == 0.2f, "in a vehicle: %f", LAST());
    fake_vs = (hap_vsense){ .dist = -1, .fade = 1, .duck = -1 };
    haptics_tick(100.5, 1); GRAINS(60);
    haptics_vehicle(0); haptics_tick(100.6, 1); GRAINS(60);
    CHECK(LAST() == 0.2f, "vehicle only off again, on foot: %f", LAST());
    CHECK(step <= 0.2f / (HAP_V_RAMP * 48000) + 1e-6f, "a step of %f (in, out of range, unreadable, in a vehicle, off)", step);
#undef GRAINS
#undef LAST
    haptics_tick(100.7, 0);
    haptics_set(0, 60); haptics_active(HAPTICS_OFF);
}

// A setting changed mid-song (Haptics timing, haptics sync, the controller delay): heard and felt within a few grains,
// not seconds later or at the next song. The samples carry their own position (a sawtooth), so what plays in each slot
// says how far from its due time it is. The haptics: due + TV delay + sync - feel. The controller speaker: due + TV
// delay only (Haptics timing moves the haptics alone), and nothing dropped, filled in or crackling around a change.
#define SAW 16384
static int saw_pos(float x, float scale) { return (int)lrintf(x * scale); }
typedef struct { int at, feel, sync, tv; } tchange;
static void run_timing(int speaker, const tchange *ch, int nch, int grains) {
    memset(&R, 0, sizeof R);
    hooked = 1;
    haptics_vehicle(0); haptics_lead(150, 250);
    haptics_set(!speaker, 100); haptics_active(HAPTICS_LIBRARY);
    haptics_feel(ch[0].feel); haptics_sync(ch[0].sync); haptics_tv_delay(ch[0].tv);
    haptics_padspk(speaker); haptics_padspk_gain(1); haptics_flush();
    static float spk[HAP_GRAIN]; static void *spk_ptr = spk;
    struct attr sa = { 0, 0, (uint64_t)(uintptr_t)&spk_ptr, 8 };
    static int16_t pcm[480 * 2]; static float hv[480];
    rng r = { 5 };
    double t0 = 2.0; long fed = 0;
    int c = 0, bad = 0, gaps = 0, jumps = 0, settle_worst = 0; double worst = 0;
    int last_pos = -1;
    for (int g = 0; g < grains; g++) {
        if (c + 1 < nch && g == ch[c + 1].at) {
            c++; haptics_feel(ch[c].feel); haptics_sync(ch[c].sync); haptics_tv_delay(ch[c].tv);
        }
        double t = t0 + g * (HAP_GRAIN / 48000.0);
        while (fed / 48000.0 < t - t0 + 0.3) {   // 10 ms chunks handed over 150 ms (the car lead) before they're due
            double due = t0 + 0.1 + fed / 48000.0;   // (the song starts 100 ms in: on time, not late from the start)
            if (speaker) {
                for (int i = 0; i < 480; i++) { int v = (int)((fed + i) % SAW) * 2 - SAW + 1; pcm[2 * i] = pcm[2 * i + 1] = (int16_t)v; }
                haptics_feed_at(0, pcm, 480, due - 0.150 + (fed ? (U(&r) - 0.5) * 0.006 : 0));   // (+-3 ms after the first: chunk continuity takes it)
            } else {
                for (int i = 0; i < 480; i++) hv[i] = ((fed + i) % SAW + 1) * (0.5f / SAW);
                haptics_push(hv, due, 480);
            }
            fed += 480;
        }
        double now = t - 0.010 - U(&r) * 0.003;
        haptics_pump(now); haptics_pump(now + 0.002 + U(&r) * 0.002);
        memset(spk, 0, sizeof spk); memset(grain, 0, sizeof grain);
        if (speaker) { got.calls = 0; cave(0xABCD0002, &sa, 1); }
        run_cave(1);
        int want_ms = ch[c].tv + (speaker ? 0 : ch[c].sync - ch[c].feel);
        int since = g - ch[c].at;   // grains since the last change
        for (int i = 0; i < HAP_GRAIN; i++) {
            float x = speaker ? spk[i] : grain[2 * i];
            int pos = speaker ? (saw_pos(x, 32768) + SAW - 1) / 2 : saw_pos(x, 2.0f * SAW) - 1;
            if (x == 0) { if (g > 60) gaps++; last_pos = -1; continue; }
            if (last_pos >= 0 && (pos - last_pos + SAW) % SAW != 1) jumps++;
            last_pos = pos;
            if (g < 60 || since < 8) continue;   // (the start; after a change, the 6 grains already in the ring, then its fade)
            // which sample plays here: due at t0 + n / 48000 with n = pos (mod SAW), the one nearest the slot's time
            double slot = t + i / 48000.0, n0 = (slot - t0 - 0.1) * 48000.0;
            double n = pos + SAW * floor((n0 - pos) / SAW + 0.5);
            double off = slot - (t0 + 0.1 + n / 48000.0) - want_ms / 1000.0;
            if (fabs(off) > worst) worst = fabs(off);
            if (fabs(off) > 0.0015) { bad++; if (since > settle_worst) settle_worst = since; }
        }
    }
    printf("  %s: worst %.2f ms off after 8 grains, %d samples off (up to %d grains after a change), %d gap samples, %d jumps\n",
           speaker ? "speaker" : "haptics", worst * 1000, bad, settle_worst, gaps, jumps);
    CHECK(!bad, "%s: %d samples more than 1.5 ms off the setting's timing, up to %d grains after a change", speaker ? "speaker" : "haptics", bad, settle_worst);
    CHECK(!gaps, "%s: %d samples of silence", speaker ? "speaker" : "haptics", gaps);
    // a short fade for each change that moves it (none for one that doesn't: Haptics timing leaves the speaker alone),
    // and the odd one-sample nudge
    int moves = 0;
    for (int k = 1; k < nch; k++) moves += speaker ? ch[k].tv != ch[k - 1].tv : ch[k].tv + ch[k].sync - ch[k].feel != ch[k - 1].tv + ch[k - 1].sync - ch[k - 1].feel;
    CHECK(jumps <= moves * (HAP_GRAIN + 16) + 32, "%s: %d samples out of order for %d changes that move it", speaker ? "speaker" : "haptics", jumps, moves);
    haptics_padspk(0); haptics_feel(20); haptics_sync(0); haptics_tv_delay(0); haptics_set(0, 60); haptics_pump(sim_now); haptics_flush();
}
static void test_timing_change(void) {
    printf("timing changed mid-song\n");
    static const tchange hap[] = { { 0, 20, 0, 0 }, { 150, 60, 0, 0 }, { 300, 30, 0, 0 }, { 450, 30, 25, 0 }, { 600, 30, -15, 0 },
                                   { 750, 30, -15, 90 }, { 900, 30, -15, 10 }, { 1050, 0, 0, 0 } };
    run_timing(0, hap, sizeof hap / sizeof *hap, 1200);
    static const tchange sp[] = { { 0, 20, 0, 0 }, { 150, 60, 0, 0 }, { 300, 0, 0, 0 }, { 450, 0, 40, 0 }, { 600, 40, 0, 120 },
                                  { 750, 40, 0, 30 }, { 900, 10, 0, 0 } };
    run_timing(1, sp, sizeof sp / sizeof *sp, 1050);
}

int main(int argc, char **argv) {
    __builtin_cpu_init();
    if (!__builtin_cpu_supports("avx")) { printf("haptics: this CPU has no AVX (the PS5's has): the cave tests can't run here\n"); return 0; }
    test_cave(argc > 1 ? argv[1] : NULL);
    test_queue();
    test_writer();
    test_tv_delay();
    test_feed();
    test_vehicle();
    test_mixer_clock();   // (after test_feed: it adds to the fed counter test_feed reads)
    test_speaker_stream();
    test_timing_change();
    printf(fails ? "haptics: %d FAILED\n" : "haptics: passed\n", fails);
    return fails != 0;
}
