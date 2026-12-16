// The radio's "gs" reply (the tuned game station), parsed in one place for Now Playing, the home screen card and the
// Radio page's station list. tests/gs_test.c runs it on the PC.
//   "<elapsed ms> <length ms> <station>\t<title>\t<artist>"  a game station tuned. Times are -1 when unknown (between
//                                                          two songs, a station being switched to) and may be any
//                                                          negative number; title / artist may be blank meanwhile
//   "S <station>"                                          a game station stopped (Stop on the phone)
//   "-"                                                    no game station (ours, the radio off, not in the game yet)
#ifndef FM_GS_H
#define FM_GS_H
#include <stdio.h>
#include <string.h>

enum { GS_NONE, GS_STOPPED, GS_ON };
typedef struct { int el, len; char station[64], title[160], artist[160]; } gs_now;

static void gs_field(char *d, size_t n, const char *s, size_t k) { if (k >= n) k = n - 1; memcpy(d, s, k); d[k] = 0; }

static int gs_parse(const char *r, gs_now *g) {
    memset(g, 0, sizeof *g); g->el = g->len = -1;
    if (!r || !r[0] || !strcmp(r, "-")) return GS_NONE;
    if (r[0] == 'S' && r[1] == ' ') {
        if (!r[2]) return GS_NONE;
        gs_field(g->station, sizeof g->station, r + 2, strlen(r + 2)); return GS_STOPPED;
    }
    int el, len, pos = 0;
    if (sscanf(r, "%d %d%n", &el, &len, &pos) < 2 || !pos || r[pos] != ' ') return GS_NONE;
    const char *sn = r + pos + 1, *ti = strchr(sn, '\t'), *ar = ti ? strchr(ti + 1, '\t') : NULL;
    size_t k = ti ? (size_t)(ti - sn) : strlen(sn);
    if (!k) return GS_NONE;   // (no station name: nothing to show)
    gs_field(g->station, sizeof g->station, sn, k);
    if (ti) { ti++; gs_field(g->title, sizeof g->title, ti, ar ? (size_t)(ar - ti) : strlen(ti)); }
    if (ar) { ar++; gs_field(g->artist, sizeof g->artist, ar, strlen(ar)); }
    g->el = el; g->len = len;
    return GS_ON;
}

// the radio's station list keeps names in 48 bytes, gs in 64: the same station when they agree that far
#define GS_NAME_CMP 47
static int gs_same_station(const char *row, const char *station) { return row[0] && !strncmp(row, station, GS_NAME_CMP); }

// the Radio page's grey line under the tuned station: "<title> · <artist>", either alone, or "" when the radio has
// neither yet (a station being switched to, its first song not known: the row says "Playing" then, nothing made up)
static void gs_song_line(const gs_now *g, char *d, size_t n) {
    if (g->title[0] && g->artist[0]) snprintf(d, n, "%s \xc2\xb7 %s", g->title, g->artist);
    else snprintf(d, n, "%s", g->title[0] ? g->title : g->artist);
}
#endif
