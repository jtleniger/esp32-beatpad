# esp32-beatpad

This repository contains firmware for an ESP32 board that reads eight piezo
drum pads. Each piezo disc makes a voltage when you tap it. One task scans all
eight inputs in a fixed rotation and samples each input 1000 times per second
(8000 conversions per second in total). Each pad has its own 1 ms peak builder
and hit detector. A hit detector uses the sharp attack to find a tap, measures
the peak in the next 6 ms, and turns the peak into MIDI velocity. This build
prints mock MIDI events over USB serial. It does not link a MIDI library yet.

The input pins and the MIDI channel and note for each pad are in
[`include/pads.h`](include/pads.h). Reorder that table, or change its channel
and note fields, to match the physical layout.

Recordings from one sensor were used to design the hit detector and the
velocity map. A later pass over the assembled eight-pad board set the per-pad
gain correction and the crosstalk limits. The analysis and the tuning values
are in [`docs/velocity.md`](docs/velocity.md).

## Hardware

- Board: ESP32 DevKit (`esp32dev`).
- Framework: Arduino.
- Sensors: eight piezo inputs. The GPIO and ADC channel for each input are in
  [`PINS.md`](PINS.md) and in `include/pads.h`.
- ADC (analog-to-digital converter): 12-bit. Raw values are 0 to 4095.

GPIO4, GPIO15, GPIO13, GPIO12, and GPIO25 are ADC2 pins. They work here because
the firmware does not start Wi-Fi or Bluetooth. Do not enable either radio
without moving those inputs to ADC1 pins.

## Build and test

This project uses PlatformIO Core from the per-user virtual environment. Add it
to `PATH` before you start PlatformIO:

```bash
export PATH="$HOME/.platformio/penv/bin:$PATH"
```

Run the host unit tests with this command:

```bash
pio test -e native
```

Build the firmware with this command:

```bash
pio run -e esp32dev
```

Write the firmware to the board with this command:

```bash
pio run -e esp32dev -t upload --upload-port /dev/ttyUSB0
```

The first build for `esp32dev` downloads the Espressif toolchain and the
Arduino framework. The host tests do not need the board. Upload and serial
input need the board.

## Run and observe

Start the serial monitor at the firmware baud rate:

```bash
pio device monitor -e esp32dev
```

The boot header has one line for each configured pad:

```text
# beatpad midi mock v2
# pads=8,rate_hz=1000,row_hz=1000
# pad=0,pin=4,adc_ch=0,channel=1,note=38,gain_q8=259
# pad=1,pin=15,adc_ch=3,channel=2,note=38,gain_q8=492
# pad=2,pin=13,adc_ch=4,channel=3,note=38,gain_q8=256
# pad=3,pin=12,adc_ch=5,channel=4,note=38,gain_q8=275
# pad=4,pin=25,adc_ch=8,channel=5,note=38,gain_q8=247
# pad=5,pin=34,adc_ch=6,channel=6,note=38,gain_q8=237
# pad=6,pin=33,adc_ch=5,channel=7,note=38,gain_q8=268
# pad=7,pin=32,adc_ch=4,channel=8,note=38,gain_q8=257
```

Tap a pad. The firmware prints one note-on line for each hit and a note-off
line 30 ms later. The channel identifies the pad:

```text
midi,note_on,ch=6,note=38,velocity=96,peak=1234,time_us=1234000
midi,note_off,ch=6,note=38,velocity=0,time_us=1264000
```

The default table gives pad 0 to pad 7 the one-based MIDI channels 1 to 8.
Change the table if your MIDI target expects a different map. The text uses
one-based channel numbers, which is the usual convention outside the wire
format.

`gain_q8` is the per-pad sensitivity correction. 256 is unity; pad 1 uses 492
because its piezo or mounting is about 1.9 times less sensitive than the rest.
The firmware multiplies each raw peak by this gain before it computes velocity.
The values come from an equal-force pass over the assembled board. Re-measure
them after changing a piezo, an amplifier, or the mounting.

A crosstalk filter drops a hit when another pad reported a hit in the previous
20 ms and the new peak is below 20 percent of the strongest such hit. This
removes the small echoes that a hard tap sends to the other pads. Isolated soft
taps and chords with comparable force still pass.

## Mock MIDI format

Each data line is CSV-like text. Lines that start with `#` are comments.

- `midi,note_on,ch=C,note=N,velocity=V,peak=P,time_us=T`: A hit started at
  time `T` in microseconds since boot. `V` is the MIDI velocity, 1 to 127,
  computed from the gain-corrected peak. `P` is the raw ADC peak.
- `midi,note_off,ch=C,note=N,velocity=0,time_us=T`: The note ended at time
  `T`. The current delay is 30 ms after the hit.
- `# overrun,total=N,time_us=T`: The serial writer fell behind. The count `N`
  shows how many samples the firmware dropped up to time `T`.
- `# missed,total=N,time_us=T`: The ADC task itself lost time and skipped `N`
  sample slots. A rising `missed` count points at the firmware or the
  scheduler, not the serial link.

The hit detector needs a sharp rise of at least 100 counts in one 1 ms row. It
then measures the largest value in the next 6 ms. The hit time is the time of
the row that crossed the threshold, not the time of the later peak. The fixed
window adds 6 ms of latency.

The peak-to-velocity map is a square root curve. The hardest comfortable tap in
the recordings peaked at raw 3419 and maps to velocity 120. The remaining 7
steps give 5.5 percent headroom below 127. The curve saturates at corrected
peak 4095. The curve, the detector thresholds, and the crosstalk limits are in
`lib/velocity/velocity.h`.

## Capture details

The ADC task runs on core 0, one of the two processors in the ESP32. It walks
the pad table in order and paces each conversion with a 125 us slot on the
64-bit timer. Each input is converted once per millisecond, and each sample has
its own timestamp.

The ADC rate is set by the piezo transient, not by the tap tempo. A tap can
happen at most about 20 times per second, but its rising edge lasts less than a
millisecond. The one-pad build sampled at 4 kHz and kept the maximum of each
group of four. With eight inputs on the same ADC, one conversion per input per
millisecond is the practical limit, so each row now holds a single conversion.
A very fast attack can peak between conversions and read slightly low; recheck
the velocity map if that matters for your pads.

A lock-free ring buffer (one writer, one reader, no lock) holds 2048 samples,
about 256 ms at the 8 kHz aggregate rate. It connects the ADC task to the
Arduino loop. The loop sends each sample to the peak builder for its pad and
runs that pad's hit detector. It then applies the pad's gain and the crosstalk
filter. The sampling path and the serial path stay separate because
`Serial.write` blocks when the UART TX buffer is full. Sparse MIDI lines do not
block for long, but the split keeps the sampler correct if a port or a host
stalls.

The sampler task does not sleep between conversions. This busy wait can stop
the idle task on core 0 and cause a watchdog reset (an automatic restart).
`setup()` calls `disableCore0WDT()` to prevent this reset. The firmware uses
more power than a low-power design because capture accuracy has priority.

## Raw recordings

The `readings/` directory holds the raw captures used to tune the detector and
the velocity curve, plus the eight-pad MIDI pass used for the gain and
crosstalk calibration. Git ignores this directory. `tools/record.py` records
the older raw CSV format (`time_us,raw,crc8`). It does not parse the mock MIDI
lines from the current firmware.

The raw formatters remain in `lib/capture` and have host tests. They document
the capture format and are ready for a future switch or a separate raw-capture
build.

## Verification limits

Host tests and an `esp32dev` compile are the available checks. Detector state,
the velocity curve, the gains, the crosstalk filter, and exact text bytes are
covered natively. ADC timing, actual baud throughput, overrun rate, real
crosstalk, and analog sensor behavior are board-only. The raw recordings cover
one pad and one amplifier. The eight-pad pass covers one assembled board.
Recheck the thresholds and the gains on other hardware.
