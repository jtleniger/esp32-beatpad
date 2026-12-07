# esp32-beatpad

This repository contains firmware for an ESP32 board that reads a piezo drum
pad. The piezo disc makes a voltage when you tap it. The firmware converts this
voltage to a digital value 4000 times per second. It keeps the maximum of every
1 ms group. A hit detector uses the sharp attack to find a tap, measures the
peak in the next 6 ms, and turns the peak into MIDI velocity. This build prints
mock MIDI events over USB serial. It does not link a MIDI library yet.

Recordings from the sensor were used to design the hit detector and the
velocity map. The analysis and the tuning values are in
[`docs/velocity.md`](docs/velocity.md).

## Hardware

- Board: ESP32 DevKit (`esp32dev`).
- Framework: Arduino.
- Sensor input: GPIO34. This pin is also labelled D34 or ADC1_CH6.
- ADC (analog-to-digital converter): 12-bit. Raw values are 0 to 4095.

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

Tap the pad. The firmware prints one note-on line for each hit and a note-off
line 30 ms later:

```text
# beatpad midi mock v1
# pin=34,channel=10,note=38,rate_hz=4000,row_hz=1000
midi,note_on,ch=10,note=38,velocity=96,peak=1234,time_us=1234000
midi,note_off,ch=10,note=38,velocity=0,time_us=1264000
```

The channel is 10, the General MIDI drum channel. The note is 38, the acoustic
snare. The text uses one-based channel numbers, which is the usual convention
outside the wire format.

## Mock MIDI format

Each data line is CSV-like text. Lines that start with `#` are comments.

- `midi,note_on,ch=C,note=N,velocity=V,peak=P,time_us=T`: A hit started at
  time `T` in microseconds since boot. `V` is the MIDI velocity, 1 to 127.
  `P` is the raw ADC peak that produced `V`.
- `midi,note_off,ch=C,note=N,velocity=0,time_us=T`: The note ended at time
  `T`. The current delay is 30 ms after the hit.
- `# overrun,total=N,time_us=T`: The serial writer fell behind. The count `N`
  shows how many samples the firmware dropped up to time `T`.
- `# missed,total=N,time_us=T`: The ADC task itself lost time and skipped `N`
  sample periods. A rising `missed` count points at the firmware or the
  scheduler.

The hit detector needs a sharp rise of at least 100 counts in one 1 ms row. It
then measures the largest value in the next 6 ms. The hit time is the time of
the row that crossed the threshold, not the time of the later peak. The fixed
window adds 6 ms of latency.

The peak-to-velocity map is a square root curve. The hardest comfortable tap in
the recordings peaked at raw 3419 and maps to velocity 120. The remaining 7
steps give 5.5 percent headroom below 127. Raw 4095 maps to 127. The curve and
the detector thresholds are in `lib/velocity/velocity.h`.

## Capture details

The firmware samples at 4 kHz. A task is a unit of scheduled work. The ADC task
runs on core 0, one of the two processors in the ESP32. It paces each sample
with the 64-bit timer. Each sample has its own timestamp.

The ADC rate is set by the piezo transient, not by the tap tempo. A tap can
happen at most about 20 times per second, but its rising edge lasts less than a
millisecond. Sampling at 1 kHz would miss the top of some hits and report a
velocity that is too low. Sampling at 4 kHz and keeping the maximum of each
group keeps the true peak.

A lock-free ring buffer (one writer, one reader, no lock) holds 1024 samples.
It connects the ADC task to the Arduino loop. The loop groups the samples into
1 ms buckets, sends each peak row to the hit detector, and writes a text line
when a hit completes. The sampling path and the serial path stay separate
because `Serial.write` blocks when the UART TX buffer is full. Sparse MIDI
lines do not block for long, but the split keeps the sampler correct if a port
or a host stalls.

The sampler task does not sleep between conversions. This busy wait can stop
the idle task on core 0 and cause a watchdog reset (an automatic restart).
`setup()` calls `disableCore0WDT()` to prevent this reset. The firmware uses
more power than a low-power design because capture accuracy has priority.

## Raw recordings

The `readings/` directory holds the raw captures used to tune the detector and
the velocity curve. Git ignores this directory. `tools/record.py` records the
older raw CSV format (`time_us,raw,crc8`). It does not parse the mock MIDI
lines from the current firmware.

The raw formatters remain in `lib/capture` and have host tests. They document
the capture format and are ready for a future switch or a separate raw-capture
build.

## Verification limits

Host tests and an `esp32dev` compile are the available checks. Detector state,
the velocity curve, and exact text bytes are covered natively. ADC timing,
actual baud throughput, overrun rate, and analog sensor behavior are board-only.
The recordings cover one pad and one amplifier. Recheck the thresholds on other
hardware.
