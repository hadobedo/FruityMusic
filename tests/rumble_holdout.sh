#!/usr/bin/env bash
# Holdout check of the bass rumble on real full-mix music with human kick labels (MDB Drums). See tests/rumble_holdout.md.
#   tests/rumble_holdout.sh                       the synthetic-ML baseline, plus candidate if it exists
#   tests/rumble_holdout.sh [NAME=]DIR [...]      each DIR holding rumble.c, rumble.h, game.h (+ any rumble_*.h)
#   RUMBLE_HOLDOUT_DATA=/path tests/rumble_holdout.sh   where the data and results live (never in git, never /tmp)
#   RUMBLE_RUN=/path                            where the trained models live (synthetic/, candidate/)
# Downloads MDB Drums (23 full mixes + kick labels, ~230 MB, CC BY-NC-SA 4.0) once, checks it against
# tests/rumble_holdout.sha256, and never uploads or copies it anywhere else. Nothing is trained or tuned on it.
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT="$PWD"
RUN="${RUMBLE_RUN:-${TMPDIR:-$HOME/.cache/tmp}/fm-real}"
DATA="${RUMBLE_HOLDOUT_DATA:-$RUN/eval}"
case "$DATA" in /tmp|/tmp/*) echo "rumble_holdout: not in /tmp" >&2; exit 2;; esac
CC="${CC:-cc}"
REV=b29e2d63c3a023506f4bf353c5b2e8a558eed135   # MDBDrums master, 2018-03-12
BASE="https://raw.githubusercontent.com/CarlSouthall/MDBDrums/$REV/MDB%20Drums"
TRACKS=(80sRock Beatles BebopJazz Britpop CoolJazz Country1 Disco FreeJazz FunkJazz FusionJazz Gospel Grunge Hendrix
        LatinJazz ModalJazz Punk Reggae Rock Rockabilly Shadows SpeedMetal SwingJazz Zeppelin)

# ---- data: fetch once, verify, decode to 48 kHz s16 stereo, kick (KD) labels only ----
mkdir -p "$DATA/mdb/full_mix" "$DATA/mdb/class" "$DATA/pcm" "$DATA/labels" "$DATA/results"
cd "$DATA/mdb"
[ -s README.md ] || curl -sSf --retry 3 "https://raw.githubusercontent.com/CarlSouthall/MDBDrums/$REV/README.md" -o README.md
for t in "${TRACKS[@]}"; do
    [ -s "class/$t.txt" ] || curl -sSf --retry 3 "$BASE/annotations/class/MusicDelta_${t}_class.txt" -o "class/$t.txt"
    [ -s "full_mix/$t.wav" ] || curl -sSf --retry 3 "$BASE/audio/full_mix/MusicDelta_${t}_MIX.wav" -o "full_mix/$t.wav"
done
sha256sum --quiet -c "$ROOT/tests/rumble_holdout.sha256" || { echo "rumble_holdout: data doesn't match tests/rumble_holdout.sha256" >&2; exit 1; }
args=()
for t in "${TRACKS[@]}"; do
    [ -s "$DATA/pcm/$t.s16" ] || ffmpeg -v error -y -i "full_mix/$t.wav" -ac 2 -ar 48000 -f s16le "$DATA/pcm/$t.s16"
    awk '$2 == "KD" { print $1 }' "class/$t.txt" > "$DATA/labels/$t.txt"
    args+=("$t" "$DATA/pcm/$t.s16" "$DATA/labels/$t.txt")
done
cd "$ROOT"

# ---- detectors ----
dirs=("$@")
if [ ${#dirs[@]} -eq 0 ]; then
    dirs=("synthetic=$RUN/synthetic")
    [ -f "$RUN/candidate/rumble.c" ] && dirs+=("candidate=$RUN/candidate")
fi
# The bench is a snapshot too: it may be mid-edit in the working tree
B="$DATA/build"; rm -rf "$B"; mkdir -p "$B/bench"; cp tests/rumble_bench.c tests/rumble_bench_shim.h tests/rumble_holdout.c "$B/bench/"
tags=()
for spec in "${dirs[@]}"; do
    if [[ "$spec" == *=* ]]; then tag="${spec%%=*}"; d="${spec#*=}"; else d="$spec"; tag="$(basename "$(cd "$d" && pwd)")"; fi
    [ "$d" = src/radio ] && [ "$tag" = radio ] && tag=current
    src="$B/src-$tag"; mkdir -p "$src"; cp "$d"/rumble*.[ch] "$d/game.h" "$src/"
    "$CC" -O2 -w -include "$B/bench/rumble_bench_shim.h" -I"$src" -c "$src/rumble.c" -o "$B/$tag.rumble.o"
    "$CC" -O2 -w -I"$src" -I"$B/bench" "$B/bench/rumble_holdout.c" "$B/$tag.rumble.o" -o "$B/$tag" -lm -lpthread
    BENCH_TAG="$tag" "$B/$tag" "${args[@]}" > "$DATA/results/$tag.jsonl"
    echo "== $tag: $d/rumble.c sha1 $(sha1sum "$src/rumble.c" | cut -c1-10), bench sha1 $(sha1sum "$B/bench/rumble_bench.c" | cut -c1-10)" >&2
    tags+=("$tag")
done
python3 -I tests/rumble_holdout.py "$DATA/results" "${tags[@]}" | tee "$DATA/results/report.txt"
echo "(report: $DATA/results/report.txt, per-clip lines: $DATA/results/<tag>.jsonl)" >&2
