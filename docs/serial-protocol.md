# Serial protocol v1

The firmware sends MIDI and diagnostic messages over USB serial at 460800
baud, 8 data bits, no parity, 1 stop bit. The link is a framed binary stream,
not text. Every frame has a sync marker and a CRC, so the receiver can start in
the middle of a stream, reject a damaged frame, and find the next one without
losing the port.

## Frame layout

| Offset | Size | Field | Value |
| --- | --- | --- | --- |
| 0 | 1 | Sync 0 | `0xA5` |
| 1 | 1 | Sync 1 | `0x5A` |
| 2 | 1 | Version | `0x01` |
| 3 | 1 | Type | `0x01` MIDI, `0x02` log |
| 4 | 1 | Length | Payload bytes, 0 to 64 |
| 5 | N | Payload | See below |
| 5+N | 1 | CRC-8 | Over bytes 2 through 4+N |

The CRC is CRC-8/ATM: polynomial `0x07`, initial value `0x00`, no reflection,
no final XOR. The check value for the ASCII string `123456789` is `0xF4`. The
same CRC covers the raw-capture CSV trailer in `lib/capture`.

A frame is at most 70 bytes. A receiver must treat the length field as
untrusted: reject a length above 64 and resynchronize.

## MIDI frames

A MIDI frame carries exactly one complete MIDI channel-voice message, without
running status. The first payload byte is the status byte, so a receiver does
not need a separate message type for note-on versus note-off.

| Status | Message | Payload length |
| --- | --- | --- |
| `0x8n` | Note off, channel n+1 | 3 |
| `0x9n` | Note on, channel n+1 | 3 |
| `0xAn` | Polyphonic key pressure | 3 |
| `0xBn` | Control change | 3 |
| `0xCn` | Program change | 2 |
| `0xDn` | Channel pressure | 2 |
| `0xEn` | Pitch bend | 3 |

The firmware currently sends only note-on and note-off on the GM percussion
channel (one-based channel 10, wire channel 9). A zero-velocity note-on is
valid MIDI but the firmware sends an explicit note-off.

Example: pad 0 is the bass drum (note 36). A hit at velocity 96 sends:

```text
A5 5A 01 01 03 99 24 60 3F
```

| Byte | Meaning |
| --- | --- |
| `A5 5A` | sync |
| `01` | protocol version |
| `01` | MIDI frame |
| `03` | three payload bytes |
| `99` | note-on, wire channel 9 (one-based channel 10) |
| `24` | note 36 |
| `60` | velocity 96 |
| `3F` | CRC |

The matching note-off, sent 30 ms after the hit, is:

```text
A5 5A 01 01 03 89 24 00 BA
```

## Log frames

A log frame carries ASCII text with no line terminator. The receiver prints it
to its diagnostic stream. The firmware uses log frames for the boot banner and
for overrun or missed-period counters:

```text
beatpad serial v1
pads=8,channel=10,row_hz=1000
pad=0,pin=4,adc_ch=0,note=36,gain_q8=259
...
overrun total=12 time_us=1234567890
missed total=0 time_us=1234567890
```

A log frame for `beatpad serial v1` is:

```text
A5 5A 01 02 11 62 65 61 74 70 61 64 20 73 65 72 69 61 6C 20 76 31 49
```

`0x11` is 17 payload bytes; `0x49` is the CRC.

## Timing and flow control

The serial path is one-way. The firmware does not wait for acknowledgements
and does not retransmit. It writes each frame with `Serial.write`, which blocks
when the UART transmit buffer is full. The ADC task never blocks; a full
sample ring is an overrun, reported in a log frame. MIDI events are sparse
(about two frames per hit), so the link stays lightly loaded.

The wire format has no timestamp. The receiver forwards each message as it
arrives. The firmware's note-off delay is generated on the board; the host does
not schedule note-offs.

## Receiver

`tools/beatpad-midi` is the reference receiver. It parses the frames and
forwards MIDI to a virtual port on Linux or macOS, or to a selected port on
Windows. The parser also tolerates garbage, partial frames, bad checksums, and
an unknown protocol version by discarding bytes until the next sync marker.
