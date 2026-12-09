#pragma once

#include <cstddef>
#include <cstdint>

#include "velocity_tuning.h"

namespace beatpad {

struct Hit {
  uint64_t micros;   // Time of the row that crossed the attack threshold.
  uint16_t peak;     // Largest raw value in the peak window.
};

// Piecewise square-root curve from corrected peak to MIDI velocity. The
// anchors live in velocity_tuning.h. It lifts soft taps out of the bottom
// steps and compresses the loud end. The calculation is integer-only, so the
// host tests and the ESP32 produce the same byte for every input.
uint8_t velocityFromPeak(uint16_t peak);

// Applies one pad's sensitivity gain and saturates at kAdcMax. The result is
// the gain-corrected peak that velocityFromPeak() consumes.
uint16_t scalePeak(uint16_t peak, uint16_t gainQ8);

// Converts the 1 kHz peak-row stream into hits. One instance owns all state;
// call push() once per row in time order. push() returns true and fills `hit`
// on the row that completes the peak window.
class HitDetector {
 public:
  bool push(uint64_t micros, uint16_t raw, Hit &hit);

 private:
  bool armed_ = true;
  bool capturing_ = false;
  uint64_t captureStartUs_ = 0;
  uint64_t lastHitUs_ = 0;
  uint16_t previousRaw_ = 0;
  uint16_t peak_ = 0;
};

// Capacity for the crosstalk filter's reference table. Raise this if
// kPadCount grows beyond it.
inline constexpr std::size_t kCrosstalkMaxPads = 16;

class CrosstalkFilter {
 public:
  // Call once per completed hit, in hit order, with the gain-corrected peak.
  // Returns false when the hit is crosstalk. Accepted hits become references
  // for later hits.
  bool accept(uint8_t pad, uint64_t micros, uint16_t peak);

 private:
  struct RecentHit {
    uint64_t micros;
    uint16_t peak;
    bool valid;
  };
  RecentHit recent_[kCrosstalkMaxPads] = {};
};

// One piezo input and the MIDI note it produces. All pads share the channel in
// include/pads.h; the note selects the drum sound. The routing table lives
// there so the physical layout can be remapped without touching the detector.
struct PadConfig {
  uint8_t pin;
  uint8_t adcChannel;
  uint8_t midiNote;
  uint16_t peakGainQ8;  // 256 is unity.
};

}  // namespace beatpad
