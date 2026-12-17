#!/usr/bin/env python3
"""Summarise tests/rumble_holdout.sh results: RESULTS_DIR TAG [TAG ...] (the first tag is the reference for deltas).

Micro-averaged over all kicks of a group: hits, false kick pulses, precision, recall, F1. 95 % intervals come from
resampling whole tracks (2000 draws, fixed seed), so they reflect how much the score depends on which songs are in
the set. Standard library only.
"""
import json, os, random, statistics, sys

JAZZ = {"BebopJazz", "CoolJazz", "FreeJazz", "FunkJazz", "FusionJazz", "LatinJazz", "ModalJazz", "SwingJazz"}
DRAWS = 2000


def load(d, tag):
    rows = {}
    for line in open(os.path.join(d, tag + ".jsonl")):
        r = json.loads(line)
        rows[(r["clip"], r["path"])] = r
    return rows


def f1(hit, kicks, false):
    p = hit / (hit + false) if hit + false else float("nan")
    r = hit / kicks if kicks else float("nan")
    return p, r, (2 * p * r / (p + r) if p + r else 0.0)


def agg(rows, clips, key="hit"):
    h = sum(rows[c][key] for c in clips)
    k = sum(rows[c]["kicks"] for c in clips)
    fp = sum(rows[c]["strong_pulses"] - rows[c][key] for c in clips) if key != "hit" else sum(rows[c]["strong_false"] for c in clips)
    return h, k, fp


def boot(fn, clips, seed=1):
    rnd = random.Random(seed)
    v = sorted(fn([rnd.choice(clips) for _ in clips]) for _ in range(DRAWS))
    return v[int(0.025 * DRAWS)], v[int(0.975 * DRAWS) - 1]


def pct(x):
    return "  -  " if x != x else f"{100 * x:4.1f}%"


def main():
    d, tags = sys.argv[1], sys.argv[2:]
    data = {t: load(d, t) for t in tags}
    clips_all = sorted({c for c, _ in data[tags[0]]})
    groups = [("all 23 tracks", clips_all), ("non-jazz (15)", [c for c in clips_all if c not in JAZZ]),
              ("jazz (8)", [c for c in clips_all if c in JAZZ])]
    secs = sum(data[tags[0]][(c, "library")]["secs"] for c in clips_all)
    nk = sum(data[tags[0]][(c, "library")]["kicks"] for c in clips_all)
    print(f"MDB Drums full mixes: {len(clips_all)} tracks, {secs / 60:.1f} min, {nk} human-labelled kicks (KD)")
    print("hit = kick pulse (>= 80/256) felt from 50 ms early to 120 ms late; strict = within +-50 ms\n")
    for path in ("station", "library"):
        print(f"### {path} path")
        hdr = f"{'detector':<11} {'group':<14} {'hit/kicks':>10} {'false':>6} {'prec':>6} {'recall':>6} {'F1':>6} {'F1 95% CI':>14} {'strictF1':>8} {'false/min':>9} {'lat med':>7} {'p90':>5} {'soft/min':>8}"
        print(hdr)
        for t in tags:
            for gname, clips in groups:
                rows = {c: data[t][(c, path)] for c in clips}
                h, k, fp = agg(rows, clips)
                p, r, f = f1(h, k, fp)
                lo, hi = boot(lambda cs: f1(*agg(rows, cs))[2], clips)
                sh, sk, sfp = agg(rows, clips, "strict_hit")
                lat = sorted(x for c in clips for x in rows[c]["lat"])
                mins = sum(rows[c]["secs"] for c in clips) / 60
                med = f"{1000 * statistics.median(lat):.0f}" if lat else "-"
                p90 = f"{1000 * lat[int(0.9 * len(lat))]:.0f}" if lat else "-"
                soft = sum(rows[c]["soft"] for c in clips) / mins
                print(f"{t:<11} {gname:<14} {h:>4}/{k:<5} {fp:>6} {pct(p):>6} {pct(r):>6} {pct(f):>6} {pct(lo) + '-' + pct(hi).strip():>14} "
                      f"{pct(f1(sh, sk, sfp)[2]):>8} {fp / mins:>9.1f} {med:>7} {p90:>5} {soft:>8.0f}")
        print()
    if len(tags) > 1:
        print(f"### F1 change against {tags[0]} (same tracks resampled together; CI excluding 0 = a real difference on this set)")
        for path in ("station", "library"):
            for t in tags[1:]:
                for gname, clips in groups:
                    a = {c: data[tags[0]][(c, path)] for c in clips}
                    b = {c: data[t][(c, path)] for c in clips}
                    dlt = lambda cs: f1(*agg(b, cs))[2] - f1(*agg(a, cs))[2]
                    lo, hi = boot(dlt, clips)
                    print(f"{path:<8} {t:<11} {gname:<14} {100 * dlt(clips):+5.1f} pts  (95% CI {100 * lo:+5.1f} to {100 * hi:+5.1f})")
        print()
    print("### per track F1, station / library (kicks)")
    print(f"{'track':<11} {'kicks':>5}  " + "  ".join(f"{t:>13}" for t in tags))
    for c in clips_all:
        cells = []
        for t in tags:
            v = [f1(data[t][(c, p)]["hit"], data[t][(c, p)]["kicks"], data[t][(c, p)]["strong_false"])[2] for p in ("station", "library")]
            cells.append(f"{100 * v[0]:5.0f} / {100 * v[1]:3.0f}  ")
        print(f"{c:<11} {data[tags[0]][(c, 'library')]['kicks']:>5}  " + "  ".join(f"{x:>13}" for x in cells))


if __name__ == "__main__":
    main()
