#pragma once

#include <cstddef>
#include <cstdint>

#include <velocity.h>

namespace beatpad {

// One piezo input and the mock MIDI event it produces. Reorder this table, or
// change the channel and note fields, to match the physical pad layout. The
// array index is the pad number printed in the boot header; it does not have
// to match a board label.
//
// GPIO4, 15, 13, 12, and 25 are ADC2 channels. ADC2 works here because the
// firmware never starts Wi-Fi or Bluetooth; enabling either would make those
// conversions fail. GPIO34, 33, and 32 are ADC1 channels.
//
// Fields: GPIO, ADC channel, MIDI channel (one-based), MIDI note.
inline constexpr std::size_t kPadCount = 8;
inline constexpr PadConfig kPads[kPadCount] = {
    {4, 0, 1, 38},   // header pin 26
    {15, 3, 2, 38},  // header pin 23
    {13, 4, 3, 38},  // header pin 15
    {12, 5, 4, 38},  // header pin 13
    {25, 8, 5, 38},  // header pin 9
    {34, 6, 6, 38},  // header pin 5
    {33, 5, 7, 38},  // header pin 8
    {32, 4, 8, 38},  // header pin 7
};

}  // namespace beatpad
