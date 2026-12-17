# Training the rumble's kick model on real recordings

The bass rumble ([src/radio/rumble.c](../src/radio/rumble.c)) decides "kick or not" with a small net (28 inputs,
16 hidden units, one output) on features of the music it hears. Its weights in the repo are trained on synthetic
songs only ([tests/rumble.c](rumble.c) `train`, written in by [tests/rumble_train.py](rumble_train.py)). This page is
the real-recording version: where the audio comes from, how the kicks are labelled, how to rebuild it and what the
result does.

The repo's `rumble.c` is **not** changed by this. The real-data weights are a candidate, written to a folder you
choose. Putting them in the repo is a separate decision (see [Status](#status)).

## Steps

Needs `python3` with numpy and scipy, `ffmpeg`, `cc`, about 8 GB free and an internet connection. Never `/tmp`
(the script refuses it).

```sh
DATA=$HOME/.cache/tmp/fm-real/train      # anywhere outside git
python3 tests/rumble_train_data.py fetch $DATA     # downloads ~4.5 GB into $DATA/raw (only the files used)
python3 tests/rumble_train_data.py build $DATA     # mixes $DATA/clips (3 GB), manifest.tsv, labels.tsv (~1 min)
python3 tests/rumble_train.py --real $DATA --out $HOME/.cache/tmp/fm-real/candidate   # ~8 min
```

`--out` gets `rumble.c` (the repo's, with only the `MODEL` block replaced and one comment line above it),
`rumble.h`, `rumble_detect.h`, `game.h`, and `report.txt`. To try it:

```sh
tests/rumble_bench.sh src/radio $HOME/.cache/tmp/fm-real/candidate   # offline benchmark, old -> new
cp $HOME/.cache/tmp/fm-real/candidate/rumble.c src/radio/rumble.c && make check   # only if adopting it
```

Everything is seeded: the selection of files (seed 1234), the mixes (777), training (4242), the synthetic songs
(the same generator and seeds as `train`). `raw/SHA256SUMS` lists every downloaded file. Building `rumble_test`
separately: `cc -std=gnu11 -O2 -o rumble_test tests/rumble.c src/radio/rumble.c -lm -pthread`, then
`rumble_test train-real DATA` (prints the model) and `rumble_test eval-real DATA val` (the report).

Settings: `RUMBLE_SYN_SONGS` (default 400) and `RUMBLE_SYN_WEIGHT` (4) for the synthetic songs mixed in;
`RUMBLE_DATA_EVERY=20` builds a small test set.

## Sources

All CC BY 4.0 or CC0. None of the audio or labels goes in the repo; the candidate weights are derived from CC BY 4.0
data, so credit the sources below wherever they're used. Nothing is uploaded.

| source | what it gives | license (checked) | where |
|---|---|---|---|
| [E-GMD](https://magenta.tensorflow.org/datasets/e-gmd) v1.0.0 (Callender, Hawthorne, Engel 2020) | human drummers on a Roland TD-17 kit (real playing, the module's sounds, 43 kits), with the MIDI they played | CC BY 4.0 (Google LLC; Magenta page and [Zenodo 4300943](https://zenodo.org/records/4300943)) | 644 takes (2 kits each at most), first 60 s, read straight out of the zip on Google's server by HTTP range |
| [GuitarSet](https://zenodo.org/records/3371780) | real acoustic guitar, 6 players, solo and comping (mono mic) | CC BY 4.0 | half the files (168) |
| [VocalSet](https://zenodo.org/records/1193957) | real singing, 20 singers, many techniques | CC BY 4.0 | 1 in 6 files of the male singers, 1 in 10 of the female ones, first 30 s (441) |
| [NSynth](https://magenta.tensorflow.org/datasets/nsynth) test set | single notes; the bass-range ones (pitch ≤ MIDI 60) of bass, guitar, keyboard, string instruments | CC BY 4.0 | 1345 notes, strung into bass lines |
| [Musopen: The Complete Chopin Collection](https://archive.org/details/musopen-chopin) | real solo piano (and one cello sonata movement) | CC0, uploaded by Musopen itself | every 4th piece (26), first 4 min |
| [Musopen: Brahms Symphony Premix](https://archive.org/details/musopen-brahms-symphony-premix) | real orchestra (Musopen's Kickstarter recordings), left channel premix | CC0 on the item, in Musopen's collection | symphonies 1–4, first 15 min |

The NSynth test set has no acoustic bass: its bass notes are synth and electronic instruments. GuitarSet, VocalSet,
the piano and the orchestra are the real-recording backing. 16 kHz NSynth notes are resampled to 48 kHz (nothing
above 8 kHz in them).

Considered and not used:

- ENST-Drums, IDMT-SMT-Drums (and the rest of IDMT-SMT), MDB Drums, MedleyDB: kept for independent testing.
- Jellyfin libraries: kept for separate evaluation.
- RBMA13 (real full mixes with human drum labels, the closest thing to what we want): the annotations are free, but
  the audio is on Bandcamp marked all rights reserved and its free download asks for an email. Not used.
- Slakh2100: synthetic (rendered MIDI), 100 GB in one archive; the repo's own synthetic songs play that role.
- MUSDB18, MoisesDB, Cambridge-MT multitracks: non-commercial or unclear terms, sign-ups, or no kick stem.
- Most "public domain" audio on the Internet Archive: the mark is set by whoever uploads, often wrongly (commercial
  albums marked PD). Only the two Musopen items above, uploaded by or collected for Musopen, were used.

## Labels

- **Kicks** come from E-GMD's MIDI: every note-on of 35 or 36 (General MIDI kick), timed through the file's tempo
  map. The drummer played those notes and the audio is the kit module rendering exactly them, so they're human
  performances with exact labels, not another detector's guess. Measured on 4645 clear kicks in 120 takes: the
  audio's kick (30–200 Hz, 25 % of its peak) starts a median 7 ms after the MIDI time (5–95 %: +2 to +29 ms), and
  part of that is the measuring filter's own delay.
- A kick **counts** (must be found) when its bass (under 120 Hz, 5 ms power, within 40 ms, in the drums alone at the
  clip's final level) reaches -47 dB. Quieter ones are neither right nor wrong. Same idea as the synthetic songs.
- The backing has no drums, so it has no kicks; any kick pulse on it is false. Caveat: the orchestra has timpani
  (counted as "not a kick" here).

## Mixes and splits

`build` mixes each E-GMD take with backing: 15 % drums alone, otherwise one backing (35 % an NSynth bass line, else
a random piece of GuitarSet, VocalSet, Chopin or Brahms, sometimes with a bass line added) at -12..+9 dB against the
drums, the whole clip peaking at -34..-6 dBFS. Plus 30 s clips of backing alone. Mono, 48 kHz, 16-bit.

Every person and piece is in one split only:

| | drums (E-GMD drummers) | backing groups | minutes with drums / without | kicks that count |
|---|---|---|---|---|
| train | drummer 1, 4, 5, 7, 8, 10 | GuitarSet players 00–03; most singers, pieces, NSynth instruments; Brahms 1, 2 | 331 / 80 | 20767 |
| tune | drummer 9 | GuitarSet player 04; ~10 % of singers, pieces, instruments (hashed); Brahms 3 | 28 / 12.5 | 2468 |
| val | drummer 3, 6 | GuitarSet player 05; ~20 % of singers, pieces, instruments; Brahms 4 | 77 / 20 | 5273 |

- **train**: fitting (frames far from kicks: every other one kept, counted double).
- **tune**: the threshold (and the choice between the two runs below).
- **val**: only reported. One caveat: run 1's val numbers were seen before run 2 was set up.

## Training

`rumble_test train-real` runs the exact detector code (`rumble_det_push`) over every clip to get its features, then
fits the same net as the synthetic training: class-balanced cross-entropy, Adam, 40 epochs, weights standardised
and folded in. A frame 12.5–30 ms after a kick's start is a kick; earlier and up to 80 ms after it isn't taught;
everything else is "not a kick". The 400 synthetic songs (seeds 1000–1399, weight 4) are mixed in so drum machines
and 808s, rare in E-GMD, aren't forgotten. The threshold is the best of `0.75 × tune F1 + 0.25 × synthetic training
F1` (0.90 here).

Two runs:

1. 150 synthetic songs, weight 2: val F1 0.858, but the seeded synthetic held-out songs (the `make check` gate)
   fell from 0.768 to 0.581, under the 0.72 floor.
2. 400 synthetic songs, weight 4 (picked on the synthetic songs, not val): the candidate.

## Results (run 2, the candidate)

Kick pulses are scored against the labels: a pulse 10 ms before to 50 ms after a kick's start finds it. "Detect" is
when the frame that fires ends; "back-dated" is the time the shake is aimed at (detect minus the detector's own
estimate of how long ago the kick started), which is what library audio, queued ahead, actually gets.

**val split** (drummers 3, 6; 77 min with drums, 20 min without):

| model | F1 | precision | recall | detect med / p90 / max | back-dated med (p10..p90) | false kicks/min with drums | without drums |
|---|---|---|---|---|---|---|---|
| candidate | **0.850** | 0.826 | 0.876 | 15.5 / 28.4 / 49.8 ms | +3.6 (-11.4..+16.7) ms | 8.1 | 17.5 |
| repo (synthetic only) | 0.620 | 0.570 | 0.679 | 19.3 / 30.9 / 49.7 ms | +3.5 (-11.2..+15.4) ms | 26.4 | 33.8 |
| old 0.3.0 detector | 0.603 | 0.472 | 0.832 | 11.1 / 27.0 / 50.0 ms | +11.1 (3.2..27.0) ms | 41.9 | 84.3 |

By backing (candidate → repo F1; false kicks/min with no drums): drums alone 0.963 → 0.875 (0 → 0); NSynth bass
lines 0.623 → 0.392 (23.9 → 45.6); GuitarSet 0.355 → 0.139 (21.1 → 61.7); VocalSet 0.749 → 0.608 (13.9 → 23.6);
Chopin 0.854 → 0.753 (13.0 → 11.0). Guitar (strummed low strings) is the weakest by far.

**tune split** (drummer 9, where the threshold was picked): candidate F1 0.771, 16.1 false kicks/min with drums, 15.7 without; the old detector 0.551.

**Synthetic held-out songs** (40, seed 900000): candidate F1 0.736 (repo 0.768), latency mean 17.9 ms, 19.8 false
kicks/min with no drums (repo 22.5).

**`make check` with the candidate built in**: everything passes except one check: "four on the floor" (seed 4242)
finds 13 of 16 kicks at -4 dB and at -30 dB, and the test wants 15. Lowering the threshold to pass it fails the
synthetic F1 check instead (0.85: F1 0.718). The test is not changed.

**Offline benchmark** ([tests/rumble_bench.sh](rumble_bench.sh), synthetic cases, current → candidate): same CPU
(~750 µs per second of audio in `rumble_feed`), same latency on library audio. Better: `kick_bassline` false kicks
105 → 75/min. Worse: `kick_bassline` recall 100 % → 42 % (precision 53 % → 40 %), `fast_doubles` 100 % → 79 %,
`trap_808_kick` 100 % → 94 %. Unchanged elsewhere (`stereo_antiphase` is 0 % for both).

## Status

Mixed. On real drummers over real backing it's clearly better than the synthetic model: F1 0.62 → 0.85, a third of
the false kicks with drums, half without. On synthetic music (house kicks over plucked bass, fast doubles) it's worse,
and it fails one `make check` test. So it's a candidate, not the default.

Limits:

- No real full mixes. The drums are real performances on an electronic kit module, mixed over real recordings that
  were never played with them: no shared room, no mastering, no bus compression, no sidechain, no real bass player
  locking to the kick. Electronic genres (808s, sidechained bass) are covered only by the synthetic songs.
- E-GMD's kits are one module's samples (43 kits); acoustic kicks recorded with real mics aren't in it.
- One drummer in tune and two in val: per-drummer variance is large and not measured.
- Val numbers of run 1 were seen before run 2 was set up (run 2 was chosen on the synthetic gate, not val).
- Not tested on a PS5 or in the game; only offline.

Next, in order of value: an independent test on the reserved sets (ENST, MDB, IDMT) and Jellyfin; real full mixes
with human kick labels under a clear license (consented multitracks with a kick stem would be ideal); E-GMD with
more kits and drummers (the zip has 444 h); a sidechained-bass and 808 set; then decide whether to adopt and update
`make check`'s four-on-the-floor case together.
