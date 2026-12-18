// Offline test: the phone app's Now Playing (texts 0 / 1, also the home screen card's), its station shuffle and the
// Radio page's station list, against a fake radio on UDP 127.0.0.1:9112 answering "np", "gs", "stations" like the real one.
// Build: cc -std=gnu11 -I<phone> -I<phone>/build -I<sdk runtime> phone_gs_test.c -lpthread   (APP_C: the app.c to test)
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

// ---- the phone API app.c calls, recorded ----
static char T[10][600]; static int32_t I[8]; static double NOW;
void phone_text(int i, const char *s) { if (i >= 0 && i < 10) snprintf(T[i], sizeof T[i], "%s", s); }
void phone_int(int i, int32_t v) { if (i >= 0 && i < 8) I[i] = v; }
void phone_card_hotkey(int on) { (void)on; }
void phone_card_show(int on) { (void)on; }
const char *phone_dir(void) { return "/nonexistent-fm-test"; }
void phone_log(const char *f, ...) { va_list a; va_start(a, f); if (getenv("V")) { vprintf(f, a); puts(""); } va_end(a); }
double phone_now(void) { return NOW; }
int phone_open_url(const char *u) { (void)u; return 0; }
int phone_text_input(const char *t, const char *i, unsigned m) { (void)t; (void)i; (void)m; return -3; }   // (PHONE_TEXT_FAILED)
int phone_text_input_result(char *o, unsigned n) { if (n) o[0] = 0; return 1; }   // (PHONE_TEXT_CANCELLED)
void phone_page(int n) { (void)n; }
int phone_picture(int i, const void *b, uint32_t n) { (void)i; (void)b; (void)n; return 0; }
int phone_repeat(void) { return 0; }
void phone_require(int i, int met) { (void)i; (void)met; }
void phone_variant(int v) { (void)v; }

#include APP_C

// ---- the fake radio ----
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static char R_NP[300], R_GS[300], R_ST[600], LOG[2000];
static void radio(const char *np, const char *gs, const char *st) {
    pthread_mutex_lock(&mu);
    if (np) snprintf(R_NP, sizeof R_NP, "%s", np);
    if (gs) snprintf(R_GS, sizeof R_GS, "%s", gs);
    if (st) snprintf(R_ST, sizeof R_ST, "%s", st);
    LOG[0] = 0; pthread_mutex_unlock(&mu);
}
static void *serve(void *arg) {
    int s = *(int *)arg; char b[256], r[700];
    for (;;) {
        struct sockaddr_in from; socklen_t fl = sizeof from;
        ssize_t n = recvfrom(s, b, sizeof b - 1, 0, (struct sockaddr *)&from, &fl); if (n <= 0) continue; b[n] = 0;
        pthread_mutex_lock(&mu);
        size_t l = strlen(LOG); snprintf(LOG + l, sizeof LOG - l, "%s|", b);
        if (!strcmp(b, "np")) snprintf(r, sizeof r, "%s", R_NP);
        else if (!strcmp(b, "gs")) snprintf(r, sizeof r, "%s", R_GS);
        else if (!strcmp(b, "stations")) snprintf(r, sizeof r, "%s", R_ST);
        else {
            static int bass;
            if (!strncmp(b, "haptics ", 8)) bass = atoi(b + 8);   // ("haptics off": 0)
            if (!strcmp(b, "spk")) snprintf(r, sizeof r, "foot 1 out tv padcar 0 vol 60 sync 0 svc 1 carlead 0 pocket 1 mode 0 radio 1 veh 0 media 7 split 0 mf -1 mc -1 overall 10 pad 0 psvc 1 muffle 0 car 1 live 0 bass %d", bass);
            else snprintf(r, sizeof r, "ok");
        }
        pthread_mutex_unlock(&mu);
        sendto(s, r, strlen(r), 0, (struct sockaddr *)&from, fl);
    }
    return NULL;
}
static int asked(const char *cmd) { char k[64]; snprintf(k, sizeof k, "%s|", cmd); pthread_mutex_lock(&mu); int r = strstr(LOG, k) != NULL; pthread_mutex_unlock(&mu); return r; }

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); puts(""); } } while (0)
static int count(const char *h, const char *n) { int c = 0; for (const char *p = h; (p = strstr(p, n)); p++) c++; return c; }

#define OURS_PLAYING "12 200 playing 1/10 vol 60 sh 0 q 0 Our Artist - Our Song"
#define OURS_IDLE    "12 200 idle 1/10 vol 60 sh 0 q 0 Our Artist - Our Song"
#define WHEEL        "1 3\nFruityMusic\tFlash FM\tNon Stop Pop"
static void np_at(double t) { NOW = t; now_playing(t); }
static void radio_page(void) { g_page = P_RADIO; g_off[P_RADIO] = 0; stations_refresh(); }

int main(void) {
    int s = socket(AF_INET, SOCK_DGRAM, 0), one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(9112); a.sin_addr.s_addr = htonl(0x7f000001);
    if (bind(s, (struct sockaddr *)&a, sizeof a)) { perror("bind 127.0.0.1:9112 (something else uses it?)"); return 2; }
    pthread_t th; pthread_create(&th, NULL, serve, &s);
    app_init();

    // 1. a game station mid-song: its song and artist (Now Playing and the card share texts 0 / 1)
    radio(OURS_IDLE, "61000 214000 Flash FM\tCall Me\tBlondie", WHEEL);
    np_at(100);
    CHECK(!strcmp(T[0], "Call Me") && !strcmp(T[1], "Blondie") && I[4] == 3, "mid-song: '%s' / '%s' (%d)", T[0], T[1], I[4]);

    // 2. between two songs (the radio: -1 -1 and the last song): still the station's song, not ours
    radio(OURS_IDLE, "-1 -1 Flash FM\tCall Me\tBlondie", NULL);
    np_at(110);   // (> 4 s after the last answer: the old app showed our held track here)
    CHECK(!strcmp(T[0], "Call Me") && !strcmp(T[1], "Blondie") && I[4] == 3, "-1 -1: '%s' / '%s' (%d)", T[0], T[1], I[4]);

    // 3. any negative play time (the radio's clock before the song's start)
    radio(OURS_IDLE, "-4200 -1 Flash FM\tCall Me\tBlondie", NULL);
    np_at(120);
    CHECK(!strcmp(T[0], "Call Me") && !strcmp(T[1], "Blondie") && I[4] == 3, "negative time: '%s' / '%s'", T[0], T[1]);
    CHECK(I[0] == 0 && I[1] == 0, "a game station shows no times (%d %d)", I[0], I[1]);

    // 4. a station being switched to: its name, a blank artist; the shuffle doesn't count it as a song change
    g_hop_on = 1; g_hop_active = 1; g_hop_t = 0;
    radio(OURS_IDLE, "-1 -1 Non Stop Pop\t\t", NULL);
    np_at(200);
    CHECK(!strcmp(T[0], "Non Stop Pop") && !strcmp(T[1], " ") && I[4] == 3, "interim: '%s' / '%s' (%d)", T[0], T[1], I[4]);
    radio(OURS_IDLE, "500 -1 Non Stop Pop\tDreams\tFleetwood Mac", NULL);
    np_at(230);
    CHECK(!strcmp(T[0], "Dreams") && !strcmp(T[1], "Fleetwood Mac"), "after interim: '%s' / '%s'", T[0], T[1]);
    CHECK(!asked("station r"), "the first song after a switch moved the station shuffle on");
    radio(OURS_IDLE, "-1 -1 Non Stop Pop\t\t", NULL);   // (a blank answer on the same station: no song change either)
    np_at(235);
    CHECK(!asked("station r"), "a blank answer moved the station shuffle on");
    radio(OURS_IDLE, "900 -1 Non Stop Pop\tDreams\tFleetwood Mac", NULL);
    np_at(236);
    CHECK(!asked("station r"), "the same song after a blank answer moved the station shuffle on");
    radio(OURS_IDLE, "300 -1 Non Stop Pop\tTake On Me\ta-ha", NULL);
    np_at(260);
    CHECK(asked("station r"), "a real song change didn't move the station shuffle on");
    g_hop_on = 0;

    // 5. stopped: as before (the station's name, "Stopped", the play glyph)
    radio(OURS_IDLE, "S Flash FM", "1 3\nFruityMusic\tFlash FM\tNon Stop Pop");
    np_at(300);
    CHECK(!strcmp(T[0], "Flash FM") && !strcmp(T[1], "Stopped") && I[4] == 1 && !(I[2] & 1), "stopped: '%s' / '%s' (%d)", T[0], T[1], I[4]);

    // 6. no game station ("-"): ours
    radio(OURS_PLAYING, "-", "0 3\nFruityMusic\tFlash FM\tNon Stop Pop");
    np_at(400);
    CHECK(!strcmp(T[0], "Our Song") && !strcmp(T[1], "Our Artist") && I[4] == 2, "ours: '%s' / '%s' (%d)", T[0], T[1], I[4]);

    // ---- the Radio page: the tuned station's song under it, nothing made up for the others ----
    radio(NULL, "61000 214000 Flash FM\tCall Me\tBlondie", WHEEL);
    radio_page();
    CHECK(strstr(T[3], "Call Me \xc2\xb7 Blondie") && !strstr(T[3], "Playing"), "list, mid-song: '%s'", T[3]);
    CHECK(count(T[3], "Call Me") == 1, "the song under more than one station: '%s'", T[3]);
    radio(NULL, "-3000 -1 Flash FM\tCall Me\tBlondie", NULL);   // (negative time: the same)
    radio_page();
    CHECK(strstr(T[3], "Call Me \xc2\xb7 Blondie") != NULL, "list, negative time: '%s'", T[3]);
    radio(NULL, "-1 -1 Flash FM\tCall Me\t", NULL);   // (title alone)
    radio_page();
    CHECK(strstr(T[3], "Call Me") && !strstr(T[3], "\xc2\xb7"), "list, title alone: '%s'", T[3]);
    radio(NULL, "-1 -1 Flash FM\t\t", NULL);   // (blank: "Playing", no song)
    radio_page();
    CHECK(count(T[3], "Playing") == 1, "list, interim: '%s'", T[3]);
    radio(NULL, "61000 214000 Non Stop Pop\tDreams\tFleetwood Mac", NULL);   // (gs already on another station than the row: no song)
    radio_page();
    CHECK(count(T[3], "Playing") == 1 && !strstr(T[3], "Dreams"), "list, other station's song: '%s'", T[3]);
    radio(NULL, "S Flash FM", NULL);   // (stopped: as before)
    radio_page();
    CHECK(count(T[3], "Playing") == 1 && !strstr(T[3], "Stopped"), "list, stopped: '%s'", T[3]);
    radio(NULL, "-", "0 3\nFruityMusic\tFlash FM\tNon Stop Pop");   // (ours tuned)
    radio_page();
    CHECK(count(T[3], "Playing") == 1, "list, ours: '%s'", T[3]);
    radio(NULL, "61000 214000 Flash FM\tCall Me\tBlondie", "-1 3\nFruityMusic\tFlash FM\tNon Stop Pop");   // (radio off)
    radio_page();
    CHECK(!strstr(T[3], "Playing") && !strstr(T[3], "Call Me") && !asked("gs"), "list, radio off: '%s'", T[3]);
    radio(NULL, "61000 214000 Flash FM\tA Very Long Song Title Indeed\tSomebody", WHEEL);   // (cut to the row)
    radio_page();
    CHECK(strstr(T[3], "\xe2\x80\xa6") != NULL, "list, long song not cut: '%s'", T[3]);

    g_page = P_SETTINGS; speaker_poll(); page_texts();
    CHECK(!strcmp(T[4], "Off"), "bass initially off: %s", T[4]);
    app_event(EV_FF_BASS);
    CHECK(asked("haptics 20") && !strcmp(T[4], "20%"), "bass up: %s", T[4]);
    app_event(EV_FF_BASS | PHONE_EV_LEFT);
    CHECK(asked("haptics off") && !strcmp(T[4], "Off"), "bass down: %s", T[4]);
    app_event(EV_FF_BASS | PHONE_EV_LEFT);
    CHECK(!strcmp(T[4], "100%"), "bass left wrap: %s", T[4]);
    app_event(EV_FF_BASS);
    CHECK(!strcmp(T[4], "Off"), "bass right wrap: %s", T[4]);

    printf("phone_gs_test: %s (%d failed)\n", fails ? "FAILED" : "all checks passed", fails);
    return fails != 0;
}
