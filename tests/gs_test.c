// Offline test: phone/gs.h, the radio's "gs" reply parsed.
#include <stdio.h>
#include "gs.h"
static int fails;
#define CHECK(c) do { if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
int main(void) {
    gs_now g; char l[400];
    CHECK(gs_parse("61000 214000 Flash FM\tCall Me\tBlondie", &g) == GS_ON && g.el == 61000 && g.len == 214000 &&
          !strcmp(g.station, "Flash FM") && !strcmp(g.title, "Call Me") && !strcmp(g.artist, "Blondie"));
    CHECK(gs_parse("-1 -1 Flash FM\tCall Me\tBlondie", &g) == GS_ON && g.el == -1 && g.len == -1 && !strcmp(g.title, "Call Me"));
    CHECK(gs_parse("-2147483647 -5 Flash FM\tCall Me\tBlondie", &g) == GS_ON && g.el == -2147483647 && !strcmp(g.artist, "Blondie"));
    CHECK(gs_parse("-1 -1 Non Stop Pop\t\t", &g) == GS_ON && !strcmp(g.station, "Non Stop Pop") && !g.title[0] && !g.artist[0]);
    CHECK(gs_parse("5 6 Name", &g) == GS_ON && !strcmp(g.station, "Name") && !g.title[0]);   // (no tabs: an older radio)
    CHECK(gs_parse("S Flash FM", &g) == GS_STOPPED && !strcmp(g.station, "Flash FM"));
    CHECK(gs_parse("-", &g) == GS_NONE && gs_parse("", &g) == GS_NONE && gs_parse(NULL, &g) == GS_NONE);
    CHECK(gs_parse("S ", &g) == GS_NONE && gs_parse("1 2 \tx\ty", &g) == GS_NONE && gs_parse("junk", &g) == GS_NONE);
    // a long title is cut to the field, never past it
    { char r[600]; memset(r, 'x', sizeof r); memcpy(r, "1 2 S\t", 6); r[sizeof r - 1] = 0;
      CHECK(gs_parse(r, &g) == GS_ON && strlen(g.title) == sizeof g.title - 1); }
    // the station list's names are 47 bytes at most: the same station when the first 47 agree
    CHECK(gs_same_station("Flash FM", "Flash FM") && !gs_same_station("Flash FM", "Flash FM 2") && !gs_same_station("", ""));
    CHECK(gs_same_station("01234567890123456789012345678901234567890123456", "0123456789012345678901234567890123456789012345678901"));
    gs_parse("1 2 A\tCall Me\tBlondie", &g); gs_song_line(&g, l, sizeof l); CHECK(!strcmp(l, "Call Me \xc2\xb7 Blondie"));
    gs_parse("1 2 A\tCall Me\t", &g); gs_song_line(&g, l, sizeof l); CHECK(!strcmp(l, "Call Me"));
    gs_parse("1 2 A\t\tBlondie", &g); gs_song_line(&g, l, sizeof l); CHECK(!strcmp(l, "Blondie"));
    gs_parse("1 2 A\t\t", &g); gs_song_line(&g, l, sizeof l); CHECK(!l[0]);
    printf("gs_test: %s (%d failed)\n", fails ? "FAILED" : "all checks passed", fails);
    return fails != 0;
}
