// hls.h - HLS playlists, for their sound: which stream of a master playlist to take, and the pieces of a media playlist.
// GPL-3.0-or-later (see LICENSE).
#pragma once
#include <stddef.h>

// A master playlist: the address of the stream to play (as written: web_join it). Sound alone goes before sound with a
// picture: the best one up to 320 kbit/s. 1: found, 0: it has none, -1: this isn't a master playlist
int hls_pick(const char *text, char *url, size_t n);

#define HLS_PIECES 32
typedef struct { long seq; int url_at, url_n; char title[128]; } hls_piece;   // url_at: in the text. title: "Artist - Title"
// why: what this player can't play in it (encrypted, fragmented MP4), or NULL. The last HLS_PIECES pieces
typedef struct { hls_piece p[HLS_PIECES]; int n, ended; double target; const char *why; } hls_list;
void hls_parse(const char *text, hls_list *l);
