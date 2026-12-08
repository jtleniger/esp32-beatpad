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
// peakGainQ8 is a per-pad sensitivity correction, measured on this board with
// readings/midi-100bpm-quarters-equal-velocity.txt. The player tapped every
// pad with the same force. The median raw peak for each pad was divided into a
// common target of 2600 and stored as a Q8 gain (256 is unity). Pad 1 is the
// outlier: it needs 1.92x. Re-measure the gains after changing a piezo,
// amplifier, or mounting.
//
// Fields: GPIO, ADC channel, MIDI channel (one-based), MIDI note, peak gain.
inline constexpr std::size_t kPadCount = 8;
static_assert(kPadCount <= beatpad::kCrosstalkMaxPads,
              "increase kCrosstalkMaxPads");
inline constexpr PadConfig kPads[kPadCount] = {
    {4, 0, 1, 38, 259},   // header pin 26
    {15, 3, 2, 38, 492},  // header pin 23
    {13, 4, 3, 38, 256},  // header pin 15
    {12, 5, 4, 38, 275},  // header pin 13
    {25, 8, 5, 38, 247},  // header pin 9
    {34, 6, 6, 38, 237},  // header pin 5
    {33, 5, 7, 38, 268},  // header pin 8
    {32, 4, 8, 38, 257},  // header pin 7
};

}  // namespace beatpad
