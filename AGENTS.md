# AGENTS.md

ESP32 firmware (PlatformIO + Arduino, `esp32dev`) that reads eight piezo drum
pads, detects taps, and prints mock MIDI note events over USB serial. This file
covers development without the physical board.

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
- `lib/velocity/` — Arduino-free hit detector, raw-peak-to-MIDI-velocity curve,
  per-pad gain correction, crosstalk filter, and mock MIDI line formatters.
  Host-testable; keep Arduino headers out of it.
- `src/main.cpp` — board glue: ADC setup, the core-0 sampling task that scans
  all pads, the ring consumer that routes each sample to its pad's 1 ms peak
  builder, the per-pad hit detectors that print note-on and note-off lines, and
  `disableCore0WDT()`.
- `include/pads.h` — the piezo GPIO, ADC channel, MIDI channel, and note table.
- `test/native/test_capture/` — Unity suite for `lib/capture`; it owns `main()`
  because the native test link has no generated runner.
- `test/native/test_velocity/` — Unity suite for `lib/velocity`; it owns
  `main()` for the same reason.
- `tools/record.py` — stdlib-only serial recorder for Debian; writes
  `readings/*.csv`.
- `README.md` — recording procedure and the data format contract.

## Constraints and conventions

- **The mock MIDI format is the current serial contract:** one text line per
  note-on, one per note-off, plus `#` metadata, overrun, and missed-period
  comments. The pad's channel, note, and peak gain come from `include/pads.h`.
  Do not change the fields without changing `lib/velocity`, the tests, and the
  docs. The raw `time_us,raw,crc8` format remains in `lib/capture` and
  `tools/record.py` for raw captures, but `src/main.cpp` no longer streams it.
- **Sampling and serial I/O must stay decoupled.** `Serial.write` blocks when
  the UART TX buffer is full; sampling in the same loop would leave holes in the
  waveform. The ADC task only pushes to the ring and never blocks. A full ring
  is an overrun (newest sample dropped), reported as a comment.
- **Sampling budget:** the ADC scans eight inputs in a fixed rotation, one
  125 us slot each, so every pad gets a 1 kHz sample stream and the peak-row
  builder makes 1000 rows/s per pad. The serial output is sparse: about one
  note-on and one note-off per hit, so the 460800 baud link is lightly loaded.
  Raising `kPadSampleRateHz` changes the slot period and the timing constants
  in `lib/velocity/velocity.h`; recheck the peak window and the tests. ADC2
  inputs (GPIO4, 15, 13, 12, 25) require Wi-Fi and Bluetooth to stay off.
- `lib/capture` targets C++17 without heap use; formatters write into
  caller-supplied buffers and return 0 on truncation.
- The sampler busy-spins, hence `disableCore0WDT()`. This is deliberate for a
  measurement firmware; do not "fix" it by adding yields that punch gaps in the
  stream.
- Style: 2-space indent, `snake_case` locals, `kCamelCase` constants, C++17,
  `#pragma once`.

## Verification limits

Host tests and an `esp32dev` compile are the available checks. Ring behavior,
peak-row timing, hit-detector state, the velocity curve, format truncation, and
exact line bytes are covered natively; ADC timing, actual baud throughput,
overrun rate, and analog sensor behavior are board-only. Recheck the detector
thresholds on a different pad or amplifier.
