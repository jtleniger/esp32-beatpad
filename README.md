# esp32-beatpad

This repository contains firmware for an ESP32 board that reads eight piezo
drum pads. Each piezo disc makes a voltage when you tap it. One task scans all
eight inputs in a fixed rotation and samples each input 1000 times per second
(8000 conversions per second in total). Each pad has its own 1 ms peak builder
and hit detector. A hit detector uses the sharp attack to find a tap, measures
the peak in the next 6 ms, and turns the peak into MIDI velocity.

The firmware sends framed MIDI messages over USB serial. The reference receiver
in [`tools/beatpad-midi`](tools/beatpad-midi) reads the serial port and sends
the messages to a MIDI port. All pads play on MIDI channel 10, the General MIDI
percussion channel, and each pad uses a different drum note. The input pins,
notes, and gains are in [`include/pads.h`](include/pads.h).

Recordings from one sensor were used to design the hit detector and the
velocity map. A later pass over the assembled eight-pad board set the per-pad
gain correction and the crosstalk limits. The analysis is in
[`docs/velocity.md`](docs/velocity.md); the knobs you edit are in
[`lib/velocity/velocity_tuning.h`](lib/velocity/velocity_tuning.h). The serial
format is in [`docs/serial-protocol.md`](docs/serial-protocol.md).

## Hardware

- Board: ESP32 DevKit (`esp32dev`).
- Framework: Arduino.
- Sensors: eight piezo inputs. The GPIO and ADC channel for each input are in
  [`PINS.md`](PINS.md) and in `include/pads.h`.
- ADC (analog-to-digital converter): 12-bit. Raw values are 0 to 4095.

The original ESP32 has no USB device controller. Its USB connector goes to a
USB-to-serial bridge, so the board cannot present itself as a USB MIDI device.
Five pads use ADC2 pins. The ESP32 radio uses ADC2, so ADC2 reads fail while
Wi-Fi or Bluetooth is active. A host program is therefore the practical MIDI
path: the board sends events over the serial bridge, and the host sends MIDI to
a virtual or hardware port.

GPIO4, GPIO15, GPIO13, GPIO12, and GPIO25 are ADC2 pins. Do not enable either
radio without moving those inputs to ADC1 pins.

## Build and test the firmware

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

## Build the receiver

The receiver is a Rust program. Install current stable Rust with rustup. On
Debian or Ubuntu, install the ALSA development headers before the first
build:

```bash
sudo apt install build-essential libasound2-dev
cd tools/beatpad-midi
cargo build --release
```

On Windows, install the Rust toolchain with rustup. The build uses the native
Windows MIDI API and needs no extra C library. Windows has no native virtual
MIDI ports. Install a loopback driver such as [loopMIDI](https://www.tobias-erichsen.de/software/loopmidi.html)
so the receiver has a port to connect to.

Run the receiver tests with this command:

```bash
cd tools/beatpad-midi
cargo test
```

## Run the receiver

List the serial and MIDI ports first:

```bash
./target/release/beatpad-midi --list
```

On Linux, start the receiver on the board's serial port:

```bash
./target/release/beatpad-midi --port /dev/ttyUSB0
```

The receiver creates a virtual ALSA MIDI port named `Beatpad`. Connect your DAW
or MIDI monitor to that port. If the DAW does not connect automatically, use
`aconnect` or the connection tool of the DAW.

Windows does not have a built-in virtual MIDI port. FL Studio cannot open the
COM port directly. Use loopMIDI or a hardware MIDI interface.

To send MIDI to FL Studio with loopMIDI:

1. Install loopMIDI.
2. Start loopMIDI and create a port named `Beatpad`.
3. Run the receiver and name that port. If `Beatpad` is the only MIDI output,
   you can omit `--midi`. Use `--list` to see the exact port names.

   ```powershell
   .\target\release\beatpad-midi.exe --port COM3 --midi "Beatpad"
   ```

4. In FL Studio, open Options > MIDI settings.
5. Enable the `Beatpad` input port.
6. Route MIDI channel 10 to a drum plugin or sampler.

The `--dump` option prints each MIDI message as hex instead of opening a MIDI
port. Use `--verbose` to print each note event and each parser error. Press
Ctrl-C to stop. The receiver sends All Notes Off on every MIDI channel.

The default serial rate is 460800 baud. Use `--baud` if you change the firmware
rate in `src/main.cpp`.

## Pad notes and gains

The default map is a standard eight-piece drum kit on GM channel 10:

| Pad | GM note | Drum sound |
| --- | --- | --- |
| 0 | 36 | Bass Drum 1 |
| 1 | 38 | Acoustic Snare |
| 2 | 42 | Closed Hi-Hat |
| 3 | 46 | Open Hi-Hat |
| 4 | 45 | Low Tom |
| 5 | 47 | Low-Mid Tom |
| 6 | 50 | High Tom |
| 7 | 49 | Crash Cymbal 1 |

The map is a starting point, not a claim about the physical pad order. Change
the notes in `include/pads.h` to match how you mounted the pads. The GM
percussion range is 35 to 81. The receiver uses one channel, so notes separate
the pads.

`gain_q8` is the per-pad sensitivity correction. 256 is unity. Pad 1 uses 492
because its piezo or mounting is about 1.9 times less sensitive than the rest.
The firmware multiplies each raw peak by this gain before it computes velocity.
The values come from an equal-force pass over the assembled board. Re-measure
them after changing a piezo, an amplifier, or the mounting.

A crosstalk filter drops a hit when another pad reported a hit in the previous
20 ms and the new peak is below 20 percent of the strongest such hit. This
removes the small echoes that a hard tap sends to the other pads. Isolated soft
taps and chords with comparable force still pass.

## Serial protocol

Every message is a frame with two sync bytes, a version, a type, a length, a
payload, and a CRC-8. MIDI frames carry one complete MIDI channel-voice
message. Log frames carry boot information and overrun counters. The receiver
can start in the middle of a stream and can recover from a damaged frame.

A note-on frame for pad 0 at velocity 96 is:

```text
A5 5A 01 01 03 99 24 60 3F
```

`99` is note-on on wire channel 9 (one-based channel 10), `24` is note 36, and
`60` is velocity 96. The full frame layout, the CRC definition, and the log
messages are in [`docs/serial-protocol.md`](docs/serial-protocol.md).

The hit detector needs a sharp rise of at least 100 counts in one 1 ms row. It
then measures the largest value in the next 6 ms. The hit time is the time of
the row that crossed the threshold, not the time of the later peak. The fixed
window adds 6 ms of latency.

The peak-to-velocity map interpolates with a square root between configurable
anchors. The defaults map the softest detected hit (raw 80) to velocity 15, a
light tap (raw 200) to 30, a typical relaxed hit (raw 2100) to 100, and the
hardest comfortable tap (raw 3400) to 120. The remaining 7 steps give 5.5
percent headroom below 127. The curve saturates at corrected peak 4095. The
anchors, the detector thresholds, and the crosstalk limits are in
`lib/velocity/velocity_tuning.h`; edit that file, rebuild, and reflash to tune
the response.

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
A very fast attack can peak between conversions and read slightly low. Recheck
the velocity map if that matters for your pads.

A lock-free ring buffer (one writer, one reader, no lock) holds 2048 samples,
about 256 ms at the 8 kHz aggregate rate. It connects the ADC task to the
Arduino loop. The loop sends each sample to the peak builder for its pad and
runs that pad's hit detector. It then applies the pad's gain and the crosstalk
filter. The sampling path and the serial path stay separate because
`Serial.write` blocks when the UART TX buffer is full. Sparse MIDI frames do not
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
the older raw CSV format (`time_us,raw,crc8`). It does not parse the framed
MIDI protocol from the current firmware.

The raw formatters remain in `lib/capture` and have host tests. They document
the capture format and are ready for a future switch or a separate raw-capture
build.

## Verification limits

Host tests and an `esp32dev` compile are the available checks. Detector state,
the velocity curve, the gains, the crosstalk filter, and exact frame bytes are
covered natively. The receiver parser also has host tests. A pseudo-terminal
test can run the full receiver without a board, but it does not test ALSA,
WinMM, or a real MIDI device.

ADC timing, actual baud throughput, overrun rate, real crosstalk, and analog
sensor behavior are board-only. The raw recordings cover one pad and one
amplifier. The eight-pad pass covers one assembled board. Recheck the
thresholds and the gains on other hardware.
