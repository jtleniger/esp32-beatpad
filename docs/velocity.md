# Hit detection and MIDI velocity

This document explains how the firmware turns a piezo waveform into one MIDI
velocity value. The numbers come from four recordings in `readings/`. That
directory is not in Git. To tune the algorithm again, record new files with the
raw-capture firmware and replay them through `beatpad::HitDetector`.

The recordings came from one pad at 4 kHz. The current eight-pad firmware
samples every input at 1 kHz, so each 1 ms row holds one conversion instead of
the peak of four. A very fast attack can read lower than in the recordings.
Recheck the velocity table after you tune the detector on the real pads.

## What the recordings show

The raw value is the largest 12-bit ADC result in one 1 ms group. The
recordings used an ADC at 4 kHz, so each raw value is the peak of four
conversions. The current eight-pad firmware produces one conversion per row.

| File | Length | Hits | Gap between hits | Peak raw | Velocity |
| --- | --- | --- | --- | --- | --- |
| `hard-taps.csv` | 9.8 s | 13 | 476 to 541 ms | 1477 to 3419 | 78 to 120 |
| `slow-taps.csv` | 27.8 s | 34 | 626 to 816 ms | 625 to 3250 | 49 to 117 |
| `fast-taps.csv` | 29.9 s | 161 | 47 to 453 ms | 144 to 2899 | 17 to 111 |
| `real-world-use.csv` | 30.0 s | 112 | 65 to 670 ms | 166 to 2791 | 20 to 108 |

The values in the table are the output of the current detector. The four files
have different playing styles, so they also show the range that the map must
cover.

### Idle level

When the pad is quiet, the raw value is 0. The largest idle value in all four
files is 40. A hit must be clearly above that level, so the detector starts at
raw 80.

### One tap

A tap has three parts:

1. A sharp attack. The first row rises by at least 100 counts in 1 ms. The
   main peak arrives 0 to 4 ms after that row. Most peaks arrive after 1 or
   2 ms.
2. A first decay. The signal often falls near 0 within 6 ms.
3. A ringdown. A second lobe usually peaks 8 to 18 ms after the main peak and
   reaches about 40 to 70 percent of the main peak. The tail can stay above the
   idle level for 40 to 80 ms.

The main peak is the strength signal. The later lobes are mechanical movement
of the piezo and the pad, not new taps.

### Overlapping taps

At a fast tempo the ringdown of one tap can overlap the next attack. The
attacks are still easy to find because they rise much faster than the ringdown.
The hard part is not the fast attack. The hard part is a late ringdown lobe
that looks like a new hit.

`hard-taps.csv` has two such movements, 49 ms and 69 ms after a main peak. A
detector that uses only amplitude and slope reports 15 hits in that file. The
correct count is 13. A detector that waits for the signal to return near idle
reports 13. `slow-taps.csv` has the same problem with 36 hits from slope only
and 34 from the idle gate.

`fast-taps.csv` contains free drumming, not a fixed pattern. Its shortest gap
is 47 ms, slightly faster than a 32nd note at 150 BPM (50 ms). All of those
short gaps return to raw 0 before the next attack, so the idle gate does not
merge them.

## Detector rules

`beatpad::HitDetector` reads the 1 kHz peak rows. It uses these rules:

1. Start a hit when the pad is armed, the row is at least `kHitFloor` (80), and
   the row is at least `kAttackRise` (100) above the previous row.
2. Measure the largest row in the next 6 ms. This is `kPeakWindowMs`. The
   window covers every observed main peak and costs 6 ms of latency.
3. Convert that peak to velocity and emit one hit.
4. Disarm. Arm again only when the signal is at or below `kIdleCeiling` (50)
   and at least `kMinHitSpacingMs` (40) ms have passed since the hit started.

The idle gate is what rejects the late ringdown lobes. The 40 ms gate is short
enough for a 50 ms tap gap and long enough to skip the first decay.

Limit: if a loud tap is followed within about 40 to 70 ms by another tap while
the first tail is still above raw 50, the detector misses the second tap. The
four recordings do not contain that case. A future version can replace the
idle gate with a model of the expected decay.

## Velocity curve

`beatpad::velocityFromPeak` maps the peak to MIDI velocity 1 to 127. The curve
is a square root between the hit floor and the comfort peak. It gives soft taps
more of the range and compresses the loud end.

- `kHitFloor` = 80. A row at or below 80 maps to velocity 1.
- `kComfortPeak` = 3400. The hardest comfortable tap in the recordings peaked
  at 3419.
- `kComfortVelocity` = 120. The hardest comfortable tap maps to 120, not 127.
  The remaining 7 steps are 5.5 percent of the MIDI range.
- Raw 4095 maps to 127. The ADC cannot report a value above 4095, so a harder
  hit that clips the ADC also stops at 127.

| Peak raw | Velocity |
| --- | --- |
| 80 | 1 |
| 144 | 17 |
| 166 | 20 |
| 273 | 30 |
| 500 | 43 |
| 625 | 49 |
| 1000 | 64 |
| 1477 | 78 |
| 2000 | 91 |
| 2689 | 106 |
| 3055 | 114 |
| 3400 | 120 |
| 4095 | 127 |

The curve uses integer math. The host tests and the ESP32 use the same
calculation, so a peak always gives the same velocity.

## Recalibration

The thresholds and the comfort point are in `lib/velocity/velocity.h`. Change
them only with new recordings from the same pad and amplifier. Check these
values:

1. The largest raw value when the pad is quiet. Keep `kIdleCeiling` above it.
2. The smallest peak that you want to report. Keep `kHitFloor` below it.
3. The smallest rise at the start of a tap. Keep `kAttackRise` below it.
4. The peak of your hardest comfortable tap. Set `kComfortPeak` to that value.
5. The velocity headroom that you want. Set `kComfortVelocity` below 127. The
   current value leaves 5.5 percent.

Run `pio test -e native` after a change. The tests cover the curve, the idle
gate, a 50 ms tap gap, a late ringdown lobe, and the 40 ms spacing limit.
