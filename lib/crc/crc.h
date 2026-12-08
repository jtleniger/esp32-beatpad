#pragma once

#include <cstddef>
#include <cstdint>

namespace beatpad {

// CRC-8 (polynomial 0x07, initial value 0x00, no reflection, no final XOR).
// Both serial formats use it: the raw capture CSV trailer and the MIDI frame
// checksum. Keeping one implementation makes the C++ formatters and the host
// recorders reject exactly the same corruption.
uint8_t crc8(const char *data, std::size_t length);

}  // namespace beatpad
