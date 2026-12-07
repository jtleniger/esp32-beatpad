# AGENTS.md

ESP32 firmware (PlatformIO + Arduino, `esp32dev`) that streams raw piezo ADC
samples over USB serial. This file covers development without the physical
board.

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

- `lib/capture/` — Arduino-free capture types: the SPSC sample ring and the CSV
  line formatters. Host-testable; keep Arduino headers out of it.
- `src/main.cpp` — board glue: ADC setup, the core-0 sampling task, the ring
  consumer that reduces each 1 ms bucket to its peak and writes serial batches,
  and `disableCore0WDT()`.
- `include/pins.h` — the piezo pin/ADC channel.
- `test/native/test_capture/` — Unity suite for `lib/capture`; it owns `main()`
  because the native test link has no generated runner.
- `tools/record.py` — stdlib-only serial recorder for Debian; writes
  `readings/*.csv`.
- `README.md` — recording procedure and the data format contract.

## Constraints and conventions

- **The serial format is a contract** with `tools/record.py` and future
  analysis: data rows are `time_us,raw,crc8`, one row per 1 ms peak; metadata,
  overruns, and missed sample periods are `#` comment lines. Do not mix columns
  without changing the recorder, the tests, and the docs.
- **Sampling and serial I/O must stay decoupled.** `Serial.write` blocks when
  the UART TX buffer is full; sampling in the same loop would leave holes in the
  waveform. The ADC task only pushes to the ring and never blocks. A full ring
  is an overrun (newest sample dropped), reported as a comment.
- **Sampling budget:** 4000 Hz ADC reduced to 1000 peak rows/s at 460800 baud
  (~40% of the link). Raising `kRowRateHz` without raising `monitor_speed` (and
  the recorder's baud) overruns the link.
- `lib/capture` targets C++17 without heap use; formatters write into
  caller-supplied buffers and return 0 on truncation.
- The sampler busy-spins, hence `disableCore0WDT()`. This is deliberate for a
  measurement firmware; do not "fix" it by adding yields that punch gaps in the
  stream.
- Style: 2-space indent, `snake_case` locals, `kCamelCase` constants, C++17,
  `#pragma once`.

## Verification limits

Host tests and an `esp32dev` compile are the available checks. Ring behavior,
format truncation, and exact line bytes are covered natively; ADC timing,
actual baud throughput, overrun rate, and analog sensor behavior are
board-only.
