# esp32-beatpad

ESP32 firmware for a velocity-sensitive piezo drum pad. The firmware samples the
piezo on GPIO34 and streams every ADC conversion over USB serial as CSV, so the
resulting recordings can be used to design and tune a velocity mapping without
guessing from the board.

## Hardware

- ESP32 DevKit (`esp32dev`), Arduino framework.
- Piezo disc input: **GPIO34**, also labelled **D34** or **ADC1_CH6**. This pin
  is input-only and has no internal pull resistor, so the load/bias network has
  to be external.

Suggested protection for a piezo, which can produce spikes well outside the
ADC's 0–3.3 V range:

```
piezo + ──[10 kΩ]──┬── GPIO34 (ADC1_CH6)
                   ├──[1 MΩ]── GND
                   ├── Schottky: GND -> GPIO34 (clamps negative swings)
                   └── Schottky: GPIO34 -> 3V3 (clamps positive swings)
piezo − ──────────── GND
```

(The clamp diodes conduct only during transients; the 10 kΩ resistor limits the
current into them.)

The ADC reads a single-ended 0–3.3 V signal at 12-bit resolution, so the
positive lobe of the piezo response is what gets recorded.

## Build and test

PlatformIO Core is in the usual per-user venv:

```bash
export PATH="$HOME/.platformio/penv/bin:$PATH"

pio test -e native          # host unit tests (g++, UBSan)
pio run -e esp32dev         # firmware compile
pio run -e esp32dev -t upload --upload-port /dev/ttyUSB0
```

The first `esp32dev` build downloads the Espressif toolchain and Arduino
framework. Flashing and serial I/O require the physical board; the host suite
does not.

## Record sensor data

Build and upload the firmware, then use the stdlib-only recorder. On Debian,
add yourself to the serial group once and log back in:

```bash
sudo usermod -aG dialout "$USER"
```

Then:

```bash
# auto-detects a single /dev/ttyUSB* or /dev/ttyACM* device, resets the board,
# records until Ctrl-C, and filters boot noise out of the stream
python3 tools/record.py

# explicit port, fixed length, named output
python3 tools/record.py --port /dev/ttyUSB0 --duration 30 -o readings/slow-taps.csv

# board already running / auto-reset not wired
python3 tools/record.py --port /dev/ttyUSB0 --no-reset
```

`pio device monitor -e esp32dev` also shows the stream, but the recorder is
preferred: it matches the 921600 baud rate, resets the board so the capture
starts at a known point, and drops ROM-boot noise instead of letting it corrupt
the CSV.

Recordings land in `readings/` by default (git-ignored). Tap at several
velocities and tempos; keep the file names descriptive.

## Data format

One ADC conversion per row, plus `#` comments:

```
# beatpad raw ADC capture v1
# pin=34,adc_channel=6,rate_hz=4000,resolution=12
# columns=time_us,raw
1234567,2048
1234817,2061
...
# overrun,total=12,time_us=9876543
```

- `time_us`: `esp_timer_get_time()` timestamp, microseconds since boot. It is
  64-bit, so it does not roll over like `micros()`.
- `raw`: 12-bit ADC result, 0–4095, taken immediately after the conversion.
- `# overrun,total=N,time_us=T`: the serial writer fell behind and the ring was
  full N times by time T, so a sample was dropped. A few are harmless; a rising
  counter means lower `kSampleRateHz`, raise the baud rate, or stop competing
  for the serial port.

Analysis can skip comments with `awk -F, '!/^#/'` or any CSV reader configured
to treat `#` as a comment. The host file also starts with `# host_utc=...` and
the port/baud, for correlating a recording with wall-clock time.

## Capture details

- Sampling: 4 kHz, paced on the 64-bit timer, in a task on core 0; timestamps
  are per sample, not reconstructed from the nominal rate.
- Transport: one lock-free SPSC ring (1024 samples) between the ADC task and the
  Arduino loop, which drains it to serial in short batches.
- `921600` baud carries ~92 kB/s; a typical sample row is 14–16 bytes, so 4 kHz
  uses ~60–70% of the link. Both rates are constants at the top of `src/main.cpp`
  (`kSampleRateHz`, `monitor_speed` in `platformio.ini`); change them together.
- The sampler task busy-waits between conversions (`disableCore0WDT()` keeps the
  idle-task watchdog quiet). The firmware is a measurement tool, not a
  low-power design.
- No hit detection, thresholding, or MIDI code is in this firmware. It records
  raw samples only.
