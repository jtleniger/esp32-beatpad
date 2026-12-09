# AGENTS.md

ESP32 firmware (PlatformIO + Arduino, `esp32dev`) that reads eight piezo drum
pads, detects taps, and sends framed MIDI note events over USB serial. A Rust
host tool receives the frames and drives a MIDI port. This file covers
development without the physical board.

## Commands

PlatformIO Core lives in `~/.platformio/penv`; it is not on `PATH` by default.

```bash
export PATH="$HOME/.platformio/penv/bin:$PATH"

pio test -e native             # host unit tests
pio run -e esp32dev            # firmware compile
pio run -e esp32dev -t upload --upload-port /dev/ttyUSB0
```

The first `esp32dev` build downloads the Espressif toolchain and framework
(several hundred MB); later builds are incremental. There is no USB device and
no ADC in this container, so upload, serial capture, and real sensor behavior
cannot be checked here.

The receiver is a Rust crate in `tools/beatpad-midi`. On Linux it needs the
ALSA development headers (`libasound2-dev` on Debian). Build and test it with:

```bash
cd tools/beatpad-midi
cargo test
cargo build --release
```

The receiver has a `--dump` mode that prints MIDI bytes as hex. With that mode,
a pseudo-terminal can carry the framed firmware output and exercise the full
parser without a board or an audio device. `--list` shows serial and MIDI
ports.

The recorder script needs no third-party packages:

```bash
python3 -m py_compile tools/record.py
python3 tools/record.py --help
```

It can be exercised without hardware against a pseudo-terminal: open a PTY
pair, run the recorder on the slave with `--no-reset`, and write CSV lines plus
noise to the master.

## Layout

- `lib/capture/` — Arduino-free capture types: the SPSC sample ring, the 1 ms
  peak builder, and the raw CSV line formatters. Host-testable; keep Arduino
  headers out of it.
- `lib/crc/` — shared CRC-8/ATM used by the raw CSV trailer and the MIDI frame
  checksum.
- `lib/velocity/` — Arduino-free hit detector, raw-peak-to-MIDI-velocity curve,
  per-pad gain correction, and crosstalk filter. Host-testable; keep Arduino
  headers out of it.
- `lib/protocol/` — framed serial protocol v1: sync, version, type, length,
  payload, CRC. Host-testable; keep Arduino headers out of it.
- `src/main.cpp` — board glue: ADC setup, the core-0 sampling task that scans
  all pads, the ring consumer that routes each sample to its pad's 1 ms peak
  builder and hit detector, the frame writer, and `disableCore0WDT()`.
- `include/pads.h` — the piezo GPIO, ADC channel, GM drum note, and per-pad
  gain table. The common one channel for every pad is `kMidiChannel`.
- `test/native/test_capture/` — Unity suite for `lib/capture`; it owns `main()`
  because the native test link has no generated runner.
- `test/native/test_velocity/` — Unity suite for `lib/velocity`; it owns
  `main()` for the same reason.
- `test/native/test_protocol/` — Unity suite for `lib/protocol`; it owns
  `main()` for the same reason.
- `tools/beatpad-midi/` — Rust serial-to-MIDI receiver and protocol parser
  tests.
- `docs/serial-protocol.md` — byte-level serial contract.
- `docs/velocity.md` — detector, velocity curve, gain, and crosstalk analysis.
- `tools/record.py` — stdlib-only serial recorder for Debian; writes
  `readings/*.csv`.

## Constraints and conventions

- **The framed serial protocol is the current contract.** `lib/protocol`
  defines a frame as `0xA5 0x5A version type length payload crc8`. MIDI frames
  carry one complete MIDI channel-voice message. Log frames carry boot text and
  counters. Do not change the frame layout, type values, CRC coverage, or the
  boot log fields without changing `lib/protocol`, `tools/beatpad-midi`, the
  tests, and `docs/serial-protocol.md`. The protocol has no timestamp and no
  acknowledgements: note-offs are generated on the board 30 ms after a hit.
- **One MIDI channel, one note per pad.** All pads use `kMidiChannel` from
  `include/pads.h`. The default is GM percussion channel 10. The default notes
  are the GM drum keys 36, 38, 42, 46, 45, 47, 50, and 49. Change notes in that
  table, not in `src/main.cpp` or `lib/protocol`.
- **Sampling and serial I/O must stay decoupled.** `Serial.write` blocks when
  the UART TX buffer is full; sampling in the same loop would leave holes in
  the waveform. The ADC task only pushes to the ring and never blocks. A full
  ring is an overrun (newest sample dropped), reported in a log frame.
- **Sampling budget:** the ADC scans eight inputs in a fixed rotation, one
  125 us slot each, so every pad gets a 1 kHz sample stream and the peak-row
  builder makes 1000 rows/s per pad. The serial output is sparse: about one
  note-on and one note-off frame per hit, so the 460800 baud link is lightly
  loaded. Raising `kPadSampleRateHz` changes the slot period and the timing
  constants in `lib/velocity/velocity_tuning.h`; recheck the peak window and
  the tests. ADC2 inputs (GPIO4, 15, 13, 12, 25) require Wi-Fi and Bluetooth
  to stay off.
- `lib/capture` and `lib/protocol` target C++17 without heap use; formatters
  write into caller-supplied buffers and return 0 on truncation.
- The sampler busy-spins, hence `disableCore0WDT()`. This is deliberate for a
  measurement firmware; do not "fix" it by adding yields that punch gaps in
  the stream.
- Style: 2-space indent, `snake_case` locals, `kCamelCase` constants, C++17,
  `#pragma once`.

## Verification limits

Host tests and an `esp32dev` compile are the available checks. Ring behavior,
peak-row timing, hit-detector state, the velocity curve, format truncation, and
exact frame bytes are covered natively. The Rust parser has its own unit tests
for fragmentation, resync, checksums, and MIDI validation. ADC timing, actual
baud throughput, overrun rate, real MIDI backends, and analog sensor behavior
are board-only or host-only. Recheck the detector thresholds on a different pad
or amplifier.
