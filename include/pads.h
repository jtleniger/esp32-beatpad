#pragma once

#include <cstddef>
#include <cstdint>

#include <velocity.h>

namespace beatpad {

// General MIDI (GM) percussion is the standard drum map. GM puts percussion
// on MIDI channel 10 (one-based), and each drum sound has its own key number,
// so every pad below uses a different note on that one channel. Change
// kMidiChannel only if your target uses a different convention; change a
// pad's midiNote to a number from the GM percussion range (35..81) or to any
// other note your instrument expects.
inline constexpr uint8_t kMidiChannel = 10;

// The GM percussion note names used by the default pad table. Common
// alternatives: 35 acoustic bass drum, 37 side stick, 39 hand clap, 40
// electric snare, 41 low floor tom, 43 high floor tom, 44 pedal hi-hat,
// 48 hi-mid tom, 51 ride cymbal 1, 53 ride bell.
namespace gm_drum {
inline constexpr uint8_t kBassDrum1 = 36;
inline constexpr uint8_t kAcousticSnare = 38;
inline constexpr uint8_t kClosedHiHat = 42;
inline constexpr uint8_t kLowTom = 45;
inline constexpr uint8_t kOpenHiHat = 46;
inline constexpr uint8_t kLowMidTom = 47;
inline constexpr uint8_t kCrashCymbal1 = 49;
inline constexpr uint8_t kHighTom = 50;
}  // namespace gm_drum

// One piezo input and the MIDI note it produces. Reorder this table, or change
// the pin, ADC channel, note, and gain fields, to match the physical pad
// layout. The array index is the pad number printed in the boot log; it does
// not have to match a board label.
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
// Fields: GPIO, ADC channel, MIDI note, peak gain.
inline constexpr std::size_t kPadCount = 8;
static_assert(kPadCount <= beatpad::kCrosstalkMaxPads,
              "increase kCrosstalkMaxPads");
static_assert(kMidiChannel >= 1 && kMidiChannel <= 16,
              "MIDI channel is one-based, 1..16");
inline constexpr PadConfig kPads[kPadCount] = {
    {4, 0, gm_drum::kBassDrum1, 259},    // header pin 26
    {15, 3, gm_drum::kAcousticSnare, 492},  // header pin 23
    {13, 4, gm_drum::kClosedHiHat, 256},    // header pin 15
    {12, 5, gm_drum::kOpenHiHat, 275},      // header pin 13
    {25, 8, gm_drum::kLowTom, 247},         // header pin 9
    {34, 6, gm_drum::kLowMidTom, 237},      // header pin 5
    {33, 5, gm_drum::kHighTom, 268},        // header pin 8
    {32, 4, gm_drum::kCrashCymbal1, 257},   // header pin 7
};

}  // namespace beatpad
