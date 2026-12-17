#!/usr/bin/env bash
# Offline rumble benchmark: builds tests/rumble_bench.c against one or more rumble.c copies and runs the same cases.
#   tests/rumble_bench.sh                         the working tree's src/radio/rumble.c
#   tests/rumble_bench.sh DIR [DIR...]            each DIR holding rumble.c, rumble.h, game.h (e.g. a saved baseline)
#   RUMBLE_BENCH_MUSIC=0 tests/rumble_bench.sh    synthetic cases only
#   RUMBLE_BENCH_TRACKS="a.flac:b.mp3"            the real music to use (colon-separated paths, optional)
#   BENCH_FTZ=1 tests/rumble_bench.sh             with denormal floats flushed to zero (shows their CPU cost)
# Excerpts are decoded into $TMPDIR (never into the repo, never uploaded). Results: $TMPDIR/rumble_bench/*.tsv
set -euo pipefail
cd "$(dirname "$0")/.."
OUT="${TMPDIR:-$HOME/.cache/tmp}/rumble_bench"; mkdir -p "$OUT/music"
CC="${CC:-cc}"
dirs=("$@"); [ ${#dirs[@]} -eq 0 ] && dirs=(src/radio)

# ---- real music (local files only; 30 s excerpts) ----
files=()
if [ "${RUMBLE_BENCH_MUSIC:-1}" != 0 ] && command -v ffmpeg >/dev/null; then
    IFS=: read -r -a tracks <<<"${RUMBLE_BENCH_TRACKS:-}"
    i=0
    for t in "${tracks[@]}"; do
        i=$((i + 1)); n="music$i"; raw="$OUT/music/$n.s16"
        [ -s "$raw" ] && [ "$OUT/music/$n.src" -nt "$t" ] && [ "$(cat "$OUT/music/$n.src")" = "$t" ] || {
            ffmpeg -v error -y -ss 60 -t 30 -i "$t" -ac 2 -ar 48000 -f s16le "$raw" || continue
            # Proxy labels, not human ones: aubio's onsets on the band under 150 Hz
            ffmpeg -v error -y -f s16le -ar 48000 -ac 2 -i "$raw" -af "lowpass=f=150,lowpass=f=150" -ac 1 "$OUT/music/$n.low.wav"
            if command -v aubioonset >/dev/null; then aubioonset -i "$OUT/music/$n.low.wav" -O energy -t 0.3 -M 0.12 -s -50 > "$OUT/music/$n.labels"
            else : > "$OUT/music/$n.labels"; fi
            echo "$t" > "$OUT/music/$n.src"
        }
        echo "$n = $(cat "$OUT/music/$n.src") (30 s from 1:00)" >&2
        files+=("$n" "$raw" proxy "$OUT/music/$n.labels")
    done
    # A real vocal recording with no drums, if there is one: every kick-style pulse is false
    v="${RUMBLE_BENCH_VOCAL:-}"
    if [ -n "$v" ] && [ -f "$v" ]; then
        ffmpeg -v error -y -t 30 -i "$v" -ac 2 -ar 48000 -f s16le "$OUT/music/vocal_take.s16" &&
            { echo "vocal_take = $v (first 30 s)" >&2; files+=(vocal_take "$OUT/music/vocal_take.s16" none -); }
    fi
fi

tags=()
for d in "${dirs[@]}"; do
    tag="$(basename "$(cd "$d" && pwd)")"; [ "$d" = src/radio ] && tag=current
    tags+=("$tag"); b="$OUT/bench-$tag"
    src="$OUT/src-$tag"; rm -rf "$src"; mkdir -p "$src"; cp "$d"/rumble*.[ch] "$d/game.h" "$src/"   # a snapshot: the file may be mid-edit
    "$CC" -O2 -w -include tests/rumble_bench_shim.h -I"$src" -c "$src/rumble.c" -o "$b.rumble.o"
    "$CC" -O2 -Wall -I"$src" tests/rumble_bench.c "$b.rumble.o" -o "$b" -lm -lpthread
    BENCH_TAG="$tag" "$b" "${files[@]}" > "$OUT/$tag.tsv"
    echo "== $tag ($d/rumble.c, sha1 $(sha1sum "$src/rumble.c" | cut -c1-10), snapshot in $src) -> $OUT/$tag.tsv"
    cut -f2- "$OUT/$tag.tsv" | column -t -s $'\t'
done

# ---- side by side (first dir vs each later one): recall, median latency, strong false pulses / min, feed CPU ----
if [ ${#tags[@]} -gt 1 ]; then
    for t in "${tags[@]:1}"; do
        echo "== ${tags[0]} -> $t (recall, precision, lat_med ms, strong_false/min, cpu_feed us/s)"
        paste "$OUT/${tags[0]}.tsv" "$OUT/$t.tsv" | awk -F'\t' 'NR>1{n=NF/2; d="";
            for (c = 5; c <= 10; c++) if ($c != $(n+c)) d = "  CHANGED";
            printf "%s\t%s\t%s -> %s\t%s -> %s\t%s -> %s\t%s -> %s\t%.0f -> %.0f%s\n",$2,$3,$5,$(n+5),$6,$(n+6),$7,$(n+7),$10,$(n+10),$15,$(n+15),d}' | column -t -s $'\t'
    done
fi
