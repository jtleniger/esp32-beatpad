#include "protocol.h"

#include <cinttypes>
#include <cstdio>
#include <cstring>

#include <crc.h>

namespace beatpad {
namespace {

std::size_t formatFrame(char *out, std::size_t capacity, uint8_t type,
                        const uint8_t *payload, std::size_t length) {
  const std::size_t total = kSerialHeaderSize + length + 1;
  if (length > kSerialMaxPayload || capacity < total) {
    if (capacity != 0) {
      out[0] = '\0';
    }
    return 0;
  }

  uint8_t *bytes = reinterpret_cast<uint8_t *>(out);
  bytes[0] = kSerialSync0;
  bytes[1] = kSerialSync1;
  bytes[2] = kSerialProtocolVersion;
  bytes[3] = type;
  bytes[4] = static_cast<uint8_t>(length);
  for (std::size_t i = 0; i < length; ++i) {
    bytes[kSerialHeaderSize + i] = payload[i];
  }
  const std::size_t crcOffset = kSerialHeaderSize + length;
  bytes[crcOffset] = crc8(reinterpret_cast<const char *>(bytes) + 2,
                          crcOffset - 2);
  return total;
}

std::size_t formatCounterFrame(char *out, std::size_t capacity,
                               const char *name, uint32_t total,
                               uint64_t micros) {
  char text[kSerialMaxPayload + 1];
  const int length = snprintf(text, sizeof(text),
                              "%s total=%" PRIu32 " time_us=%" PRIu64, name,
                              total, micros);
  if (length < 0 || static_cast<std::size_t>(length) > kSerialMaxPayload) {
    if (capacity != 0) {
      out[0] = '\0';
    }
    return 0;
  }
  return formatLogFrame(out, capacity, text);
}

}  // namespace

std::size_t formatMidiNoteOnFrame(char *out, std::size_t capacity,
                                  uint8_t channel, uint8_t note,
                                  uint8_t velocity) {
  if (channel < 1 || channel > 16 || note > 127 || velocity > 127) {
    if (capacity != 0) {
      out[0] = '\0';
    }
    return 0;
  }
  const uint8_t payload[] = {
      static_cast<uint8_t>(0x90 | (channel - 1)), note, velocity};
  return formatFrame(out, capacity, kSerialFrameMidi, payload, sizeof(payload));
}

std::size_t formatMidiNoteOffFrame(char *out, std::size_t capacity,
                                   uint8_t channel, uint8_t note) {
  if (channel < 1 || channel > 16 || note > 127) {
    if (capacity != 0) {
      out[0] = '\0';
    }
    return 0;
  }
  const uint8_t payload[] = {static_cast<uint8_t>(0x80 | (channel - 1)), note,
                             0};
  return formatFrame(out, capacity, kSerialFrameMidi, payload, sizeof(payload));
}

std::size_t formatLogFrame(char *out, std::size_t capacity, const char *text) {
  const std::size_t length = strlen(text);
  if (length > kSerialMaxPayload) {
    if (capacity != 0) {
      out[0] = '\0';
    }
    return 0;
  }
  return formatFrame(out, capacity, kSerialFrameLog,
                     reinterpret_cast<const uint8_t *>(text), length);
}

std::size_t formatOverrunFrame(char *out, std::size_t capacity,
                               uint32_t totalOverruns, uint64_t micros) {
  return formatCounterFrame(out, capacity, "overrun", totalOverruns, micros);
}

std::size_t formatMissedFrame(char *out, std::size_t capacity,
                              uint32_t totalMissedPeriods, uint64_t micros) {
  return formatCounterFrame(out, capacity, "missed", totalMissedPeriods,
                            micros);
}

}  // namespace beatpad
