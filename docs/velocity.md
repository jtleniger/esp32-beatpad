# Hit detection and MIDI velocity

This document explains how the firmware turns a piezo waveform into one MIDI
velocity value. The numbers come from four raw recordings and one eight-pad
MIDI recording in `readings/`. That directory is not in Git. To tune the
algorithm again, record new files with the raw-capture firmware and replay them
through `beatpad::HitDetector`, or record a new MIDI pass with the current
firmware.

The raw recordings came from one pad at 4 kHz. The current eight-pad firmware
samples every input at 1 kHz, so each 1 ms row holds one conversion instead of
the peak of four. A very fast attack can read lower than in the recordings.
Recheck the velocity table after you tune the detector on the real pads. The
MIDI recording uses the current 1 kHz row stream and the assembled board.

## What the recordings show

The raw value is the largest 12-bit ADC result in one 1 ms group. The
recordings used an ADC at 4 kHz, so each raw value is the peak of four
conversions. The current eight-pad firmware produces one conversion per row.

| File | Length | Hits | Gap between hits | Peak raw | Velocity |
| --- | --- | --- | --- | --- | --- |
| `hard-taps.csv` | 9.8 s | 13 | 476 to 541 ms | 1477 to 3419 | 87 to 121 |
| `slow-taps.csv` | 27.8 s | 34 | 626 to 816 ms | 625 to 3250 | 63 to 119 |
| `fast-taps.csv` | 29.9 s | 161 | 47 to 453 ms | 144 to 2899 | 26 to 116 |
| `real-world-use.csv` | 30.0 s | 112 | 65 to 670 ms | 166 to 2791 | 28 to 115 |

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

## Eight-pad calibration

`readings/midi-100bpm-quarters-equal-velocity.txt` is one pass over the
assembled 2x4 pad. The player tapped quarter notes at 100 BPM with a constant
force, started at the bottom-left pad, and moved counterclockwise. The file has
83 note-on lines. 64 are real taps: four taps on each pad, 536 to 636 ms apart.
The other 19 are crosstalk.

### Sensitivity

The median raw peak of each pad comes from its eight real taps. The assembled
pads differ by up to 1.9x. Pad 1 (GPIO15) is the outlier. The firmware
multiplies each raw peak by a fixed-point gain before the velocity curve. The
common target is raw 2600.

| Pad | GM note | Median raw peak | Gain Q8 | Gain | Corrected median |
| --- | --- | --- | --- | --- | --- |
| 0 | 36 | 2570 | 259 | 1.012 | 2600 |
| 1 | 38 | 1352 | 492 | 1.922 | 2598 |
| 2 | 42 | 2596 | 256 | 1.000 | 2596 |
| 3 | 46 | 2416 | 275 | 1.074 | 2595 |
| 4 | 45 | 2694.5 | 247 | 0.965 | 2600 |
| 5 | 47 | 2803.5 | 237 | 0.926 | 2596 |
| 6 | 50 | 2485 | 268 | 1.047 | 2601 |
| 7 | 49 | 2594.5 | 257 | 1.004 | 2604 |

Before correction, the eight pads produced mean velocities of about 84 to 114.
After correction, every pad's median maps to velocity 112. The remaining spread
within one pad is the player's own force variation, from about 1 to 10 velocity
steps (standard deviation).

The gains are calibration data for this board. A different piezo, amplifier,
or mounting changes them. The MIDI frame carries only status, note, and
velocity. The boot log frame prints `gain_q8` for each pad.

### Crosstalk

A hard tap sends a smaller copy of the waveform to the other pads. The
recording has 19 such hits, 23 percent of all note-ons. They arrive 2 to 11 ms
after the real attack and reach 102 to 256 raw counts (velocity 11 to 28). That
is at most 19 percent of the source raw peak, or 17 percent after gain
correction. Pairs seen in the recording:
pad 0 to pad 1, pad 0 to pad 2, pad 0 to pad 3, pad 1 to pad 0, pad 1 to pad 2,
pad 1 to pad 3, pad 4 to pad 6, pad 6 to pad 4, and pad 7 to pad 4.

`beatpad::CrosstalkFilter` rejects a hit when another pad accepted a stronger
hit in the previous 20 ms and the new peak is below 20 percent of that
strongest hit. The comparison uses gain-corrected peaks. Isolated soft taps
pass. A 2- or 3-pad chord passes when its pads are within a factor of five of
each other. A deliberate chord note below 20 percent of the loudest note is
dropped; play that pad harder if you need it.

The filter runs after hit detection, so a rejected crosstalk hit still uses the
pad's 40 ms spacing gate. A real hit on the same pad within 40 ms after a
crosstalk hit can be lost. The recording did not contain that case because its
taps are 536 ms apart or more.

## Detector rules

`beatpad::HitDetector` reads the 1 kHz peak rows. It uses these rules:

1. Start a hit when the pad is armed, the row is at least `kHitFloor` (80), and
   the row is at least `kAttackRise` (100) above the previous row. With the
   default values the rise test is the binding one: a row that is 100 counts
   above the previous row is always above 80. Lower `kAttackRise` first if
   light attacks are missed; `kHitFloor` only becomes a separate gate when it
   is above `kAttackRise`.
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

`beatpad::velocityFromPeak` maps the gain-corrected peak to MIDI velocity 1 to
127 through the anchors in `lib/velocity/velocity_tuning.h`. Between two
anchors the curve uses a square root, so soft taps get more of the MIDI range
than a straight line would give them. The calculation uses integer math. The
host tests and the ESP32 use the same calculation, so a peak always gives the
same velocity.

The default anchors are:

| Anchor | Corrected peak | Velocity | Why |
| --- | --- | --- | --- |
| Softest hit | 80 | 15 | `kHitFloor`; below 15 a tap is often inaudible on room speakers |
| Light tap | 200 | 30 | lifts the bottom of the range |
| Typical relaxed hit | 2100 | 100 | median of `real-world-use.csv` |
| Hardest comfortable | 3400 | 120 | 7 steps of headroom below 127 |
| ADC clip | 4095 | 127 | gain correction and ADC saturate here |

The curve starts at velocity 15, not 1. This is deliberate. MIDI velocity 1 to
10 is very quiet or silent on many samplers and room speakers, so a soft tap
that only reached raw 80 to 100 used to disappear. A corrected peak at or below
the first anchor maps to its velocity; the detector does not emit peaks below
`kHitFloor`.

`kCurveMidPeak` and `kCurveMidVelocity` are the main tuning knob. Set them to
your own typical peak and the velocity you want there. The default 2100 is the
median peak of the relaxed playing in `real-world-use.csv`, and 100 is
middle-high in the 1 to 127 range. Raise the low anchors to lift ghost
notes; lower them to hold the soft end back. Moving the middle velocities
toward `kComfortVelocity` compresses the dynamic range; moving them toward the
first anchor restores it.

| Corrected peak | Velocity |
| --- | --- |
| 80 | 15 |
| 144 | 26 |
| 166 | 28 |
| 273 | 44 |
| 500 | 58 |
| 625 | 63 |
| 1000 | 75 |
| 1477 | 87 |
| 2000 | 98 |
| 2100 | 100 |
| 2689 | 113 |
| 3055 | 117 |
| 3400 | 120 |
| 4095 | 127 |

The previous single square-root curve mapped 2100 to 94 and the softest
recorded hit at 166 to 20. The new anchors lift those to 100 and 28 while
keeping the same 7-step headroom above the hardest comfortable tap.

## Recalibration

The detector thresholds, velocity anchors, and crosstalk limits are in
`lib/velocity/velocity_tuning.h`. The per-pad gains are in `include/pads.h`.
Change them only with new recordings from the same board. Check these values:

1. The largest raw value when the pad is quiet. Keep `kIdleCeiling` above it.
2. The smallest peak that you want to report. Keep `kHitFloor` below it. If
   light taps are missed, lower `kAttackRise` first: the trigger is a rise
   test, and `kHitFloor` does nothing while `kAttackRise` is at least
   `kHitFloor`.
3. The smallest rise at the start of a tap. Keep `kAttackRise` below it.
4. The velocity for the softest hit. Raise `kCurveFloorVelocity` if ghost notes
   are still inaudible.
5. The peak and velocity of a typical relaxed hit. Set `kCurveMidPeak` to the
   median gain-corrected peak and `kCurveMidVelocity` to the velocity you want
   there.
6. The peak of your hardest comfortable tap. Set `kComfortPeak` to that value
   after gain correction.
7. The velocity headroom that you want. Set `kComfortVelocity` below 127. The
   current value leaves 5.5 percent.
8. The per-pad gains. Tap every pad with the same force, take the median raw
   peak of each pad, and set `peakGainQ8` to `2600 / median * 256`. The current
   gains come from `readings/midi-100bpm-quarters-equal-velocity.txt`.
9. The crosstalk limits. `kCrosstalkRatioQ8` must sit above the strongest
   crosstalk fraction that you measure. `kCrosstalkWindowMs` must cover the
   latest crosstalk arrival. The current values are 20 percent and 20 ms.

Run `pio test -e native` after a change. The tests cover the curve, the gains,
the idle gate, a 50 ms tap gap, a late ringdown lobe, the 40 ms spacing limit,
and crosstalk rejection next to comparable chords.
