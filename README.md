# esp32-beatpad

This repository contains firmware for an ESP32 board that reads a piezo drum
pad. The piezo disc makes a voltage when you tap it. The firmware converts this
voltage to a digital value 4000 times per second. It sends each value to a
computer over USB serial as CSV (comma-separated values). Recordings from the
sensor help design and tune the map from tap strength to MIDI velocity. MIDI
velocity is the hit strength value.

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

The first build for `esp32dev` downloads the Espressif toolchain and the Arduino
framework. The host tests do not need the board. Upload and serial input need
the board.

## Record sensor data

Build and upload the firmware before you record data. On Debian, give your user
access to the serial port. Add the user to the `dialout` group one time, then
log out and log in again:

```bash
sudo usermod -aG dialout "$USER"
```

The recorder uses only the Python standard library. If you connect one serial
device, this command finds it, resets the board, and records until you press
Ctrl-C:

```bash
python3 tools/record.py
```

This command selects the port, the record length, and the output file:

```bash
python3 tools/record.py --port /dev/ttyUSB0 --duration 30 -o readings/slow-taps.csv
```

If the board already runs, or if the reset does not work, stop the reset:

```bash
python3 tools/record.py --port /dev/ttyUSB0 --no-reset
```

`pio device monitor -e esp32dev` also shows the data. Use the recorder for
captures. The recorder uses 921600 baud (symbols per second on the serial
line), resets the board for a known start, and removes boot noise from the CSV.

The recorder writes files to `readings/` by default. Git ignores this directory.
Tap the pad at different strengths and speeds. Use clear file names.

## Data format

The firmware sends one row for each ADC conversion. Lines that start with `#`
are comments:

```
# beatpad raw ADC capture v1
# pin=34,adc_channel=6,rate_hz=4000,resolution=12
# columns=time_us,raw
1234567,2048
1234817,2061
...
# overrun,total=12,time_us=9876543
```

- `time_us`: Time in microseconds (one millionth of a second) since boot. The
  value is 64-bit, so it does not wrap after 71 minutes.
- `raw`: 12-bit ADC result, 0 to 4095. The firmware records the result after
  each conversion.
- `# overrun,total=N,time_us=T`: The serial writer fell behind. The count `N`
  shows how many samples the firmware dropped up to time `T` because the ring
  buffer was full. A ring buffer is a fixed-size queue. A few overruns are safe.
  If the counter increases, lower `kSampleRateHz`, increase the baud rate, or
  stop other programs that use the serial port.

Use `awk -F, '!/^#/'` or a CSV reader that treats `#` as a comment to skip the
comments. The host file starts with `# host_utc=...`, the port, and the baud.
Use these values to match a recording to a clock time.

## Capture details

The firmware samples at 4 kHz. Each sample has its own timestamp. A task is a
unit of scheduled work. The ADC task runs on core 0, one of the two processors
in the ESP32. It paces each sample with the 64-bit timer.

A lock-free ring buffer (one writer, one reader, no lock) holds 1024 samples.
It connects the ADC task to the Arduino loop. The loop sends the samples to the
serial port in short batches.

921600 baud carries about 92 kB/s. A typical row is 14 to 16 bytes, so 4 kHz
uses about 60 to 70 percent of the link. The sample rate and the baud are
constants at the top of `src/main.cpp` and `platformio.ini`. Change them
together.

The sampler task does not sleep between conversions. This busy wait can stop the
idle task on core 0 and cause a watchdog reset (an automatic restart). `setup()`
calls `disableCore0WDT()` to prevent this reset. The firmware uses more power
than a low-power design because capture accuracy has priority.

This firmware does not detect hits or apply thresholds. It does not send MIDI.
It only records raw samples.
