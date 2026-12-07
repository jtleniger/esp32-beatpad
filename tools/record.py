#!/usr/bin/env python3
"""Record piezo peak rows from the beatpad over USB serial.

The firmware samples at 4 kHz and emits one CSV row per 1 ms bucket
(`time_us,raw,crc8`) plus `#` metadata comments. This tool opens the port at
the firmware's baud rate, optionally resets the board so the capture starts
from boot, verifies each row's CRC-8, and appends the valid rows to a file. It
deliberately uses only the Python standard library (no pyserial), because
Debian has everything it needs out of the box.

Examples:
    python3 tools/record.py --port /dev/ttyUSB0
    python3 tools/record.py --duration 30 --output readings/slow-taps.csv
    python3 tools/record.py --no-reset        # board already running
"""

from __future__ import annotations

import argparse
import datetime
import fcntl
import glob
import os
import select
import struct
import sys
import termios
import time
import tty

# termios names the standard rates; 460800 is the firmware default.
BAUD_RATES = {
    rate: getattr(termios, f"B{rate}")
    for rate in (115200, 230400, 460800, 921600, 1000000, 2000000)
    if hasattr(termios, f"B{rate}")
}

TIOCM_DTR = getattr(termios, "TIOCM_DTR", 0x002)
TIOCM_RTS = getattr(termios, "TIOCM_RTS", 0x004)

# A serial adapter that never sends a newline must not grow memory forever.
MAX_PENDING_BYTES = 1 << 20


def pick_port(explicit: str | None) -> str:
    if explicit:
        return explicit
    # by-id names survive replugging; fall back to the old device names.
    candidates = sorted(glob.glob("/dev/serial/by-id/*"))
    if not candidates:
        candidates = sorted(glob.glob("/dev/ttyUSB*") + glob.glob("/dev/ttyACM*"))
    if not candidates:
        raise SystemExit("no serial device found; pass --port /dev/ttyUSB0")
    if len(candidates) > 1:
        listing = "\n  ".join(candidates)
        raise SystemExit(f"multiple serial devices found; pass --port:\n  {listing}")
    return candidates[0]


def open_port(path: str, baud: int) -> int:
    fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        tty.setraw(fd, termios.TCSANOW)
        attributes = termios.tcgetattr(fd)
        attributes[4] = attributes[5] = BAUD_RATES[baud]
        termios.tcsetattr(fd, termios.TCSANOW, attributes)
    except Exception:
        os.close(fd)
        raise
    return fd


def set_modem_lines(fd: int, *, dtr: bool | None = None,
                    rts: bool | None = None) -> None:
    bits = fcntl.ioctl(fd, termios.TIOCMGET)
    if dtr is not None:
        bits = (bits | TIOCM_DTR) if dtr else (bits & ~TIOCM_DTR)
    if rts is not None:
        bits = (bits | TIOCM_RTS) if rts else (bits & ~TIOCM_RTS)
    fcntl.ioctl(fd, termios.TIOCMSET, struct.pack("I", bits))


def reset_board(fd: int) -> None:
    """Pulse the usual CP2102/CH340 auto-reset circuit into normal boot mode.

    DTR is held deasserted so GPIO0 stays high (run, not download); RTS is the
    active-low reset line.
    """
    set_modem_lines(fd, dtr=False, rts=True)
    time.sleep(0.15)
    set_modem_lines(fd, dtr=False, rts=False)


HEX_DIGITS = frozenset(b"0123456789abcdefABCDEF")


def crc8(data: bytes) -> int:
    """CRC-8/ATM (polynomial 0x07, initial value 0x00) used by the firmware."""
    crc = 0
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = ((crc << 1) ^ 0x07) & 0xFF if crc & 0x80 else (crc << 1) & 0xFF
    return crc


def classify_line(line: bytes) -> str:
    """Classify one serial line as comment, sample, bad_crc, or noise.

    `bad_crc` is a structurally valid row whose checksum does not match: the
    bytes arrived corrupted. `noise` is anything that is not a row at all, such
    as boot text or a line mangled past recognition.
    """
    if line.startswith(b"#"):
        return "comment"
    parts = line.split(b",")
    if len(parts) != 3:
        return "noise"
    timestamp, raw, check = parts
    if not timestamp.isdigit() or not raw.isdigit():
        return "noise"
    if len(check) != 2 or any(byte not in HEX_DIGITS for byte in check):
        return "noise"
    expected = crc8(timestamp + b"," + raw)
    return "sample" if int(check, 16) == expected else "bad_crc"


def default_output_path() -> str:
    stamp = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    return os.path.join("readings", f"piezo-{stamp}.csv")


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Record raw piezo ADC samples from the beatpad firmware."
    )
    parser.add_argument("--port", help="serial device (auto-detected if omitted)")
    parser.add_argument(
        "--baud", type=int, default=460800, choices=sorted(BAUD_RATES),
        help="serial baud rate (default: 460800, matching the firmware)",
    )
    parser.add_argument(
        "--output", "-o", help="output CSV path (default: readings/piezo-<utc>.csv)"
    )
    parser.add_argument(
        "--duration", type=float, metavar="SECONDS",
        help="stop after this many seconds (default: until Ctrl-C)",
    )
    parser.add_argument(
        "--no-reset", action="store_true",
        help="do not pulse DTR/RTS; use when the board is already streaming",
    )
    parser.add_argument(
        "--keep-all", action="store_true",
        help="write every received byte, including boot noise (default: filter)",
    )
    args = parser.parse_args(argv)
    if args.duration is not None and args.duration <= 0:
        parser.error("--duration must be positive")
    return args


def main(argv: list[str]) -> int:
    args = parse_args(argv)
    port = pick_port(args.port)
    output = args.output or default_output_path()
    output_dir = os.path.dirname(os.path.abspath(output))
    os.makedirs(output_dir, exist_ok=True)

    try:
        fd = open_port(port, args.baud)
    except OSError as exc:
        raise SystemExit(f"cannot open {port}: {exc}") from exc

    header = (
        "# beatpad piezo recording\n"
        f"# host_utc={datetime.datetime.now(datetime.timezone.utc).isoformat(timespec='seconds')}\n"
        f"# port={port},baud={args.baud}\n"
        "# columns=time_us,raw,crc8\n"
    ).encode()

    samples = 0
    comments = 0
    bad_crc = 0
    dropped = 0
    pending = bytearray()
    read_failed = False

    print(f"recording {port} at {args.baud} baud -> {output}", file=sys.stderr)
    print("tap the pad at different velocities and tempos; Ctrl-C to stop",
          file=sys.stderr)

    try:
        with open(output, "wb", buffering=1 << 20) as sink:
            sink.write(header)
            sink.flush()

            if not args.no_reset:
                try:
                    reset_board(fd)
                except OSError as exc:
                    print(f"warning: reset failed ({exc}); continuing", file=sys.stderr)

            started = time.monotonic()
            deadline = started + args.duration if args.duration else None
            last_flush = time.monotonic()
            try:
                while True:
                    now = time.monotonic()
                    if deadline is not None and now >= deadline:
                        break
                    timeout = 0.5 if deadline is None else min(0.5, deadline - now)
                    ready, _, _ = select.select([fd], [], [], timeout)
                    if not ready:
                        continue

                    try:
                        chunk = os.read(fd, 65536)
                    except BlockingIOError:
                        continue
                    except OSError as exc:
                        print(f"serial read failed: {exc}", file=sys.stderr)
                        read_failed = True
                        break
                    if not chunk:
                        continue

                    if args.keep_all:
                        sink.write(chunk)
                    else:
                        pending.extend(chunk)
                        while True:
                            newline = pending.find(b"\n")
                            if newline < 0:
                                break
                            raw_line = bytes(pending[:newline])
                            del pending[:newline + 1]
                            raw_line = raw_line.rstrip(b"\r")
                            if not raw_line:
                                continue
                            kind = classify_line(raw_line)
                            if kind == "sample":
                                sink.write(raw_line + b"\n")
                                samples += 1
                            elif kind == "comment":
                                sink.write(raw_line + b"\n")
                                comments += 1
                            elif kind == "bad_crc":
                                bad_crc += 1
                            else:
                                dropped += 1
                        if len(pending) > MAX_PENDING_BYTES:
                            dropped += 1
                            pending.clear()

                    now = time.monotonic()
                    if now - last_flush >= 0.5:
                        sink.flush()
                        last_flush = now
            except KeyboardInterrupt:
                pass

            # A final unterminated row is still usable data.
            if pending and not args.keep_all:
                raw_line = bytes(pending).rstrip(b"\r")
                pending.clear()
                kind = classify_line(raw_line)
                if kind == "sample":
                    sink.write(raw_line + b"\n")
                    samples += 1
                elif kind == "comment":
                    sink.write(raw_line + b"\n")
                    comments += 1
                elif kind == "bad_crc":
                    bad_crc += 1
                else:
                    dropped += 1
    finally:
        os.close(fd)

    elapsed = time.monotonic() - started
    rate = samples / elapsed if elapsed > 0 else 0.0
    print(
        f"stopped: {samples} peak rows in {elapsed:.1f} s ({rate:.0f}/s), "
        f"{comments} comment lines, {bad_crc} bad-CRC rows, "
        f"{dropped} non-sample lines dropped",
        file=sys.stderr,
    )
    if read_failed:
        return 1
    if samples == 0 and not args.keep_all:
        print(
            "warning: no valid peak rows seen; check the sensor input, --baud and --no-reset",
            file=sys.stderr,
        )
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
