# Rumble holdout check (real music, human kick labels)

An offline score of the bass rumble on real full-mix songs where people marked every kick drum hit. It uses the same
mock clock, fake controller and feed timing as [rumble_bench.c](rumble_bench.c) (it includes that file), so its
numbers mean the same thing as the bench's.

```sh
tests/rumble_holdout.sh                          # pre-ML and synthetic-ML baselines, plus .../candidate if it's there
tests/rumble_holdout.sh pre-ML=DIR new=src/radio # any dirs holding rumble.c, rumble.h, game.h (+ rumble_*.h)
```

Data and results live in `RUMBLE_HOLDOUT_DATA` (default `$RUMBLE_RUN/eval`), never in git and never
in `/tmp`. A full run takes a few seconds once the data is there, and gives the same numbers every time.

## The data

[MDB Drums](https://github.com/CarlSouthall/MDBDrums) (Southall et al., ISMIR 2017): 23 MedleyDB songs, 21.8 minutes,
1539 kicks labelled `KD`. Full mixes only (drums with the rest of the band). It's pinned to commit `b29e2d6` and
checked against [rumble_holdout.sha256](rumble_holdout.sha256).

- License: CC BY-NC-SA 4.0 (audio and labels). Fine for this private, non-commercial evaluation. Don't commit,
  upload or redistribute the audio, and don't ship anything trained on it.
- It's a holdout: never train or tune the detector on it. If it's ever used for tuning, these numbers stop meaning
  anything and a different set is needed.
- ENST-Drums needs a signed request to its authors, and IDMT-SMT-Drums is drum-only (no full mixes), so they aren't
  used here.

## Scores

- **hit**: a kick pulse (strength ≥ 80 of 256) felt from 50 ms early to 120 ms late, same as the bench. **strict**
  uses ±50 ms; on the station path it mostly measures the feed's built-in delay rather than the detector.
- **false**: kick pulses with no labelled kick. **soft/min**: weaker held-bass pulses (not scored).
- Precision, recall and F1 are pooled over all kicks in a group. The 95 % intervals resample whole songs, so they
  show how much the result depends on which songs are in the set. With 23 songs they're wide.
- Groups: all, non-jazz (15) and jazz (8). The jazz songs have soft, sparse "feathered" kicks under walking bass,
  which is far from what most radio stations play.

## Known limits

- 23 songs, all from one studio session collection (MusicDelta), mostly rock and jazz, no electronic or hip-hop.
- Every labelled kick counts, even ones too quiet to feel or that the mix buries.
- Same mock-timing limits as the bench (no jitter, no motor response, CPU is this PC).
