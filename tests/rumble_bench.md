# Rumble benchmark

An offline, repeatable check of the bass rumble ([src/radio/rumble.c](../src/radio/rumble.c)): does the controller
pulse on kicks, how late, how often it pulses when there's no kick, and what it costs. It never talks to a PS5 or
the game.

```sh
tests/rumble_bench.sh                                  # the working tree's rumble.c
tests/rumble_bench.sh OLD_DIR src/radio                # compare: OLD_DIR holds an older rumble.c, rumble.h, game.h (+ any rumble_*.h)
RUMBLE_BENCH_MUSIC=0 tests/rumble_bench.sh             # synthetic cases only (no ffmpeg needed)
RUMBLE_BENCH_TRACKS="/path/a.flac:/path/b.mp3" tests/rumble_bench.sh
BENCH_FTZ=1 tests/rumble_bench.sh                      # denormal floats flushed to zero (to see their CPU cost)
```

Results go to `$TMPDIR/rumble_bench/<tag>.tsv`, with a snapshot of each source it built in `src-<tag>/` (the file can
be mid-edit). Given two or more dirs it also prints a before → after table. Needs `cc`; `ffmpeg` and `aubioonset`
for the real-music rows. Nothing is added to the Makefile or `make check`.

## How it works

- [rumble_bench_shim.h](rumble_bench_shim.h) is force-included into the `rumble.c` under test. Its `clock_gettime`,
  `usleep`/`nanosleep`, `pthread_create`/`pthread_detach` go to the bench. So time is a mock clock, and the shake
  thread runs on the bench's own thread, one sleep at a time: every run gives the same pulses.
- `game_native` is a fake controller: it records each call's time, duration and strength, and returns 0.
- Audio is handed over in chunks the way the player does: library audio 150 ms before it's heard (lead set to
  match, so calibration is assumed right) in 1024-frame chunks; game-station audio (path 2) right after it plays, in
  1600-frame chunks (~33 ms). Both chunk sizes are guesses at what the real feeds do.
- Rumble strength is 100 %. A pulse of 80 or more (of 256) counts as a kick pulse; weaker ones are held bass. Both
  the old code (kick ≥ 96, bass ≤ 72) and the new one (kick 55–100 % of 160, bass 20–50 %) fall on either side.
- A pulse is felt one script frame after the call (+35 ms). A labelled kick is hit when an unused kick pulse lands
  from 50 ms early to 120 ms late.

## Columns

| column | meaning |
|---|---|
| recall | labelled kicks that got a kick pulse |
| precision | kick pulses that were on a kick |
| lat_med / p90 / max | when the hit pulse is felt, against the kick (negative: early) |
| strong_false_per_min | kick pulses with no kick |
| soft_extra_per_min | held-bass pulses (wanted under held bass, not on a bare kick or a voice) |
| max_missed_run | most kicks in a row with no kick pulse |
| held_cover | share of held-bass time with the pad shaking (cases with held bass) |
| pulses_in_silence | pulses during the silent tail of `quiet_-30dB` |
| cpu_feed / cpu_thread | CPU µs per second of audio in `rumble_feed` / in the shake thread (this PC, `-O2`) |

## Cases

Synthetic (48 kHz, 12 s, labels are exact):

- `kick_120`: four on the floor with hats
- `kick_bassline`: house kicks with an off-beat plucked bass (bass notes are not kicks)
- `sustained_808`: long sub notes, soft attacks, no drums (no kick pulses wanted, held buzz wanted)
- `trap_808_kick`: kicks over a held 808
- `quiet_-30dB`: `kick_120` 30 dB down, then 3 s of silence
- `loud_then_quiet`: 4 s loud, then 18 dB quieter (a breakdown, a quiet song after a loud one)
- `vocals`: a male-range sung line (fundamental 98–165 Hz, so it reaches the bass band), no drums
- `stereo_left_only`: kicks hard left
- `stereo_antiphase`: kicks with the right channel inverted, which cancels in mono (rare in real mixes; an edge case)
- `fast_174`: kicks on 8ths at 174 BPM (172 ms apart)
- `fast_doubles`: double kicks 100 ms apart, then 16th-note rolls at 140 BPM (107 ms)

Real audio (30 s from 1:00, decoded into `$TMPDIR`, never copied into the repo or uploaded):

- Optional recordings supplied through `RUMBLE_BENCH_TRACKS` (colon-separated paths). Their labels
  are **proxy labels**: aubio's onsets on the audio low-passed at 150 Hz. That's another detector, not a person, so
  treat recall there as agreement with it, and it marks bass-note onsets too.
- `vocal_take`: a raw vocal recording with no drums (set `RUMBLE_BENCH_VOCAL` to its path): every kick pulse is false.

I didn't find openly licensed music with human kick labels that's quick to fetch. A set like that would make the
real-music rows a real score instead of a proxy.

## Known limits

- The mock clock is exact: no scheduler jitter, no late script frames, no audio-feed jitter.
- The game's own ducking, the in-car muffling and the pad motor's response aren't modelled. The bench only checks
  when calls are made and how strong they are, not what the hand feels.
- CPU is on this PC, not a PS5, but before → after ratios should carry over. The old and new detectors both slow
  down a lot on very quiet or decaying audio because of denormal floats (`BENCH_FTZ=1` shows the difference).
- The new detector is trained on synthetic drums and bass, and these cases are synthetic too (written separately,
  without looking at its training data). The real-music and vocal rows are the more independent check.
