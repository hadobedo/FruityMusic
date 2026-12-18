// inet.h - internet radio for the player (main.c): the Radio Browser directory (radio-browser.info, free, no key),
// favourites and the last station (DATA_DIR/internet.txt), and the two lists the phone shows: 0 the choices (genres,
// countries), 1 stations. Lookups run on a thread of their own; the phone asks again until a list is ready.
// GPL-3.0-or-later (see LICENSE).
#pragma once
#include <stddef.h>
#include "../sources/source.h"

typedef struct { char uuid[40], name[96], url[1024], cc[4], codec[16], favicon[512]; int kbps, hls; } inet_st;

int  inet_start(void (*log)(const char *fmt, ...), const char *file);   // file: favourites and the last station
void inet_stop(void);
// what to look up: "fav", "pop", "genres", "countries", "tag <genre>", "cc <country code>", "name <text>". 0, -1: unknown
int  inet_find(const char *what);
// "<ready|loading|error> <total>\t<heading or the error>", then a line a row: "<line 1>\t<line 2>\t<flags>" (flags: '*' a
// favourite, '=' playing, '>' opens a list). Returns the length
int  inet_list(int which, int off, int n, char *out, size_t on);
// a row: 1, a station (into st); 0, a choice: its stations are being looked up into list 1; -1: no such row
int  inet_pick(int which, int i, inet_st *st);
int  inet_fav(int i);           // list 1's row i in or out of the favourites: 1 in, 0 out, -1 no such row
int  inet_fav_st(const inet_st *st);   // the same for a station (Now Playing's)
int  inet_is_fav(const char *uuid);
// the favourite after (dir 1) / before (-1) uuid; not a favourite: the first / last. 0, -1: there are none
int  inet_fav_step(const char *uuid, int dir, inet_st *out);
int  inet_last(inet_st *out);   // the last station played: 0, -1 none
void inet_playing(const inet_st *st);   // NULL: none. Saved as the last one; the directory is told it was picked (once)
const char *inet_sub(const inet_st *st, char *out, size_t n);   // "US · MP3 128k"
extern const source src_inet;   // only its cover(): a station's logo (key: the logo's address)
