// hls.c - see hls.h. After FruitChat's video/hls.c (GPL-3.0), for sound.
// GPL-3.0-or-later (see LICENSE).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hls.h"

static const char *eol(const char *s) { const char *e = strchr(s, '\n'); return e ? e : s + strlen(s); }
static int attr(const char *s, const char *e, const char *name, char *out, size_t n) {   // NAME=value or NAME="value"
    size_t l = strlen(name); int q = 0; out[0] = 0;
    for (const char *from = s; s < e; s++) {
        if (*s == '"') { q = !q; continue; }
        if (q || (size_t)(e - s) <= l || strncmp(s, name, l) || s[l] != '=' || (s > from && s[-1] != ',' && s[-1] != ':' && s[-1] != ' ')) continue;
        s += l + 1; char end = ','; if (s < e && *s == '"') { end = '"'; s++; }
        size_t k = 0; while (s < e && *s != end && *s != '\r' && k + 1 < n) out[k++] = *s++;
        out[k] = 0; return 1;
    }
    return 0;
}

int hls_pick(const char *m, char *url, size_t un) {
    int best = -1, master = 0; char sound[64] = ""; url[0] = 0;   // sound: the group of sound streams the pick uses
    for (const char *s = m; *s; ) {
        const char *e = eol(s);
        if (!strncmp(s, "#EXT-X-STREAM-INF:", 18)) {
            char v[256], g[64]; int kb = 0; master = 1;
            if (attr(s, e, "BANDWIDTH", v, sizeof v)) kb = atoi(v) / 1000;
            int pic = attr(s, e, "RESOLUTION", v, sizeof v);
            if (attr(s, e, "CODECS", v, sizeof v) && (strstr(v, "avc1") || strstr(v, "hvc1") || strstr(v, "hev1"))) pic = 1;
            attr(s, e, "AUDIO", g, sizeof g);
            const char *u = *e ? e + 1 : e;
            while (*u == '#' || *u == '\r' || *u == '\n') { const char *x = eol(u); u = *x ? x + 1 : x; }
            const char *ue = eol(u); size_t n = (size_t)(ue - u); while (n && (u[n - 1] == '\r' || u[n - 1] == ' ')) n--;
            // sound alone: 10000 +, up to 320 the more the better, above it the less; with a picture: the least
            int score = pic ? 4000 - (kb > 3999 ? 3999 : kb) : kb <= 320 ? 10000 + kb : 9000 - (kb > 4000 ? 4000 : kb);
            if (n && n < un && score > best) { best = score; memcpy(url, u, n); url[n] = 0; snprintf(sound, sizeof sound, "%s", pic ? g : ""); }
        } else if (!strncmp(s, "#EXT-X-MEDIA:", 13)) master = 1;
        s = *e ? e + 1 : e;
    }
    if (sound[0] || (master && best < 0)) for (const char *s = m; *s; ) {   // the sound as a stream of its own
        const char *e = eol(s); char t[16], g[64], u[1024];
        if (!strncmp(s, "#EXT-X-MEDIA:", 13) && attr(s, e, "TYPE", t, sizeof t) && !strcmp(t, "AUDIO") && attr(s, e, "GROUP-ID", g, sizeof g) &&
            (!sound[0] || !strcmp(g, sound)) && attr(s, e, "URI", u, sizeof u) && strlen(u) < un) { snprintf(url, un, "%s", u); best = 1; break; }
        s = *e ? e + 1 : e;
    }
    return !master ? -1 : best >= 0;
}

void hls_parse(const char *t, hls_list *l) {
    long seq = 0; char title[128] = ""; int have = 0;
    l->n = l->ended = 0; l->target = 6; l->why = NULL;
    for (const char *s = t; *s; ) {
        const char *e = eol(s); size_t n = (size_t)(e - s); while (n && (s[n - 1] == '\r' || s[n - 1] == ' ')) n--;
        if (!strncmp(s, "#EXT-X-MEDIA-SEQUENCE:", 22)) seq = atol(s + 22);
        else if (!strncmp(s, "#EXT-X-TARGETDURATION:", 22)) { l->target = atof(s + 22); if (!(l->target >= 1)) l->target = 1; if (l->target > 30) l->target = 30; }
        else if (!strncmp(s, "#EXT-X-ENDLIST", 14)) l->ended = 1;
        else if (!strncmp(s, "#EXT-X-KEY:", 11)) { char m[32]; if (attr(s, e, "METHOD", m, sizeof m) && strcmp(m, "NONE")) l->why = "its stream is encrypted"; }
        else if (!strncmp(s, "#EXT-X-MAP:", 11) || !strncmp(s, "#EXT-X-BYTERANGE:", 17)) l->why = "its stream format isn't supported";
        else if (!strncmp(s, "#EXTINF:", 8)) {   // some put the song here: #EXTINF:10,title="Song",artist="Who"
            char a[60], b[60]; have = 1; title[0] = 0;
            if (attr(s + 8, e, "title", a, sizeof a) && a[0]) {
                if (attr(s + 8, e, "artist", b, sizeof b) && b[0]) snprintf(title, sizeof title, "%s - %s", b, a);
                else snprintf(title, sizeof title, "%s", a);
            }
        } else if (n && *s != '#' && have) {
            if (l->n == HLS_PIECES) { memmove(l->p, l->p + 1, (HLS_PIECES - 1) * sizeof *l->p); l->n--; }
            hls_piece *p = &l->p[l->n++]; p->seq = seq++; p->url_at = (int)(s - t); p->url_n = (int)n; memcpy(p->title, title, sizeof title);
            have = 0;
        }
        s = *e ? e + 1 : e;
    }
}
