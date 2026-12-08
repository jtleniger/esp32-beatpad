#pragma once

#include <cstddef>
#include <cstdint>

namespace beatpad {

// Beatpad serial protocol v1.
//
// The serial link carries framed MIDI channel-voice messages and text log
// lines. A frame is:
//
//   0xA5 0x5A version type length payload... crc8
//
//   byte 0..1  sync bytes, so a host that joins mid-stream can resync
//   byte 2     protocol version (1)
//   byte 3     frame type (1 = MIDI channel voice, 2 = UTF-8/ASCII log text)
//   byte 4     payload length, 0..kSerialMaxPayload
//   byte 5..   payload
//   last       CRC-8/ATM over version, type, length, and payload
//
// A MIDI payload is one complete MIDI message without running status:
// status byte first, then the data bytes. The firmware sends note-on and
// note-off only. A log payload is text with no line terminator; the receiver
// prints it to its diagnostic stream.
inline constexpr uint8_t kSerialSync0 = 0xA5;
inline constexpr uint8_t kSerialSync1 = 0x5A;
inline constexpr uint8_t kSerialProtocolVersion = 1;
inline constexpr uint8_t kSerialFrameMidi = 0x01;
inline constexpr uint8_t kSerialFrameLog = 0x02;
inline constexpr std::size_t kSerialHeaderSize = 5;
inline constexpr std::size_t kSerialMaxPayload = 64;
inline constexpr std::size_t kSerialMaxFrameSize =
    kSerialHeaderSize + kSerialMaxPayload + 1;
inline constexpr std::size_t kMidiFrameCapacity = kSerialHeaderSize + 3 + 1;

// A formatter returns the number of bytes written. On an invalid argument or
// a buffer that cannot hold the whole frame it returns 0 and, when capacity is
// nonzero, writes an empty string. Frames are binary; they are not NUL
// terminated on success.
std::size_t formatMidiNoteOnFrame(char *out, std::size_t capacity,
                                  uint8_t channel, uint8_t note,
                                  uint8_t velocity);
std::size_t formatMidiNoteOffFrame(char *out, std::size_t capacity,
                                   uint8_t channel, uint8_t note);
std::size_t formatLogFrame(char *out, std::size_t capacity, const char *text);
std::size_t formatOverrunFrame(char *out, std::size_t capacity,
                               uint32_t totalOverruns, uint64_t micros);
std::size_t formatMissedFrame(char *out, std::size_t capacity,
                              uint32_t totalMissedPeriods, uint64_t micros);

}  // namespace beatpad
