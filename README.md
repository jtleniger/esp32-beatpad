# esp32-beatpad

This repository contains firmware for an ESP32 board that reads a piezo drum
pad. The piezo disc makes a voltage when you tap it. The firmware converts this
voltage to a digital value 4000 times per second. It sends the maximum of every
1 ms group to a computer over USB serial as CSV (comma-separated values). The
peak of each group is the same peak the 4 kHz stream would have shown, so the
hit strength stays exact while the link carries four times less data.
Recordings from the sensor help design and tune the map from tap strength to
MIDI velocity. MIDI velocity is the hit strength value.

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
captures. The recorder uses 460800 baud (symbols per second on the serial
line), resets the board for a known start, checks each row's CRC-8, and removes
boot noise from the CSV.

The recorder writes files to `readings/` by default. Git ignores this directory.
Tap the pad at different strengths and speeds. Use clear file names.

## Data format

The firmware sends one row for each 1 ms group of ADC conversions. Lines that
start with `#` are comments:

```
# beatpad peak-hold ADC capture v2
# pin=34,adc_channel=6,rate_hz=4000,row_hz=1000,resolution=12
# columns=time_us,raw,crc8
1234000,2048,14
1235000,2061,9A
...
# overrun,total=12,time_us=9876543
# missed,total=3,time_us=9876543
```

- `time_us`: Start of the 1 ms group, in microseconds (one millionth of a
  second) since boot. The value is 64-bit, so it does not wrap after 71
  minutes. Group starts land on an exact 1 ms grid.
- `raw`: The largest 12-bit ADC result in that group, 0 to 4095. The firmware
  converts four times per group, so this is the peak of the four conversions.
- `crc8`: Two hexadecimal digits. This is a CRC-8 checksum (polynomial `0x07`,
  initial value `0x00`) of the text `time_us,raw`. The recorder drops a row
  when the checksum does not match. That turns a corrupted byte into a counted
  error instead of a wrong but plausible reading.
- `# overrun,total=N,time_us=T`: The serial writer fell behind. The count `N`
  shows how many samples the firmware dropped up to time `T` because the ring
  buffer was full. A ring buffer is a fixed-size queue. A few overruns are safe.
- `# missed,total=N,time_us=T`: The ADC task itself lost time and skipped `N`
  sample periods. A rising `missed` count points at the firmware or the
  scheduler. If `missed` stays at zero while rows are absent, the loss is on
  the serial or host side.

Use `awk -F, '!/^#/'` or a CSV reader that treats `#` as a comment to skip the
comments. The host file starts with `# host_utc=...`, the port, and the baud.
Use these values to match a recording to a clock time.

## Capture details

The firmware samples at 4 kHz. A task is a unit of scheduled work. The ADC task
runs on core 0, one of the two processors in the ESP32. It paces each sample
with the 64-bit timer. Each sample has its own timestamp.

The ADC rate is set by the piezo transient, not by the tap tempo. A tap can
happen at most about 100 times per second, but its rising edge lasts less than
a millisecond. Sampling at 1 kHz would miss the top of some hits and report a
velocity that is too low. Sampling at 4 kHz and keeping the maximum of each
group keeps the true peak.

A lock-free ring buffer (one writer, one reader, no lock) holds 1024 samples.
It connects the ADC task to the Arduino loop. The loop groups the samples into
1 ms buckets and sends one peak row per bucket in short batches.

460800 baud carries about 46 kB/s. A typical row is 16 to 18 bytes, and there
are 1000 rows per second, so the link is about 35 to 40 percent full. The
sample rate, row rate, and baud are constants at the top of `src/main.cpp` and
`platformio.ini`. Change them together and recheck this budget.

The sampler task does not sleep between conversions. This busy wait can stop the
idle task on core 0 and cause a watchdog reset (an automatic restart). `setup()`
calls `disableCore0WDT()` to prevent this reset. The firmware uses more power
than a low-power design because capture accuracy has priority.

This firmware does not detect hits or apply thresholds. It does not send MIDI.
It only records per-millisecond peaks.
