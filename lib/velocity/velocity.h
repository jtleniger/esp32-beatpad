#pragma once

#include <cstddef>
#include <cstdint>

namespace beatpad {

// Values measured from the four captures in readings/ (all raw values are
// 12-bit ADC peaks of one 1 ms bucket):
//   idle noise:  0..40
//   hit peaks:  144..3419
//   attack rise: at least 100 counts in one 1 ms row
//   ringdown:   a second lobe 8..18 ms after the main peak, then a tail that
//               can stay above the idle level for 40..80 ms
// The thresholds below sit between those groups. They are calibration values,
// not universal constants: check them again on a different pad or amplifier.
inline constexpr uint16_t kIdleCeiling = 50;
inline constexpr uint16_t kHitFloor = 80;
inline constexpr uint16_t kAttackRise = 100;

// A hit is the first sharp rise. The peak is the largest row in the next
// 6 ms, which covers every observed attack (0..4 ms to peak). Waiting 6 ms
// costs a small, fixed latency and keeps the peak measurement independent of
// the ringdown shape.
inline constexpr uint32_t kPeakWindowMs = 6;
// The piezo continues to move after the attack. Do not accept another hit
// until the signal has returned to the idle ceiling and 40 ms have passed.
// A 32nd note at 150 BPM is 50 ms, so this still allows the fastest realistic
// tap.
inline constexpr uint32_t kMinHitSpacingMs = 40;

// The hardest comfortable tap in the recordings peaked at 3419. Map it to
// velocity 120, not 127. The 7 remaining steps are 5.5 percent of the MIDI
// range. A harder tap can still reach 127 before the ADC clips at 4095.
inline constexpr uint16_t kComfortPeak = 3400;
inline constexpr uint8_t kComfortVelocity = 120;
inline constexpr uint8_t kMaxVelocity = 127;
// The ADC is 12-bit. Gain correction saturates here, not at 65535.
inline constexpr uint16_t kAdcMax = 4095;
// Fixed-point gain scale for the per-pad sensitivity correction. 256 is
// unity; 492 is 1.923.
inline constexpr uint16_t kUnityGainQ8 = 256;
// Keep 5 to 10 percent of the velocity range as headroom above the hardest
// comfortable tap. 7 of 127 steps is 5.5 percent.
static_assert(kComfortVelocity < kMaxVelocity,
              "comfort velocity must leave headroom");
static_assert(kMaxVelocity - kComfortVelocity >= 6,
              "headroom must be at least 5 percent");
static_assert(kMaxVelocity - kComfortVelocity <= 13,
              "headroom must be at most 10 percent");

struct Hit {
  uint64_t micros;   // Time of the row that crossed the attack threshold.
  uint16_t peak;     // Largest raw value in the peak window.
};

// Square-root curve from raw peak to MIDI velocity. It keeps soft taps out of
// the bottom two or three steps and compresses the loud end. The curve is
// defined by kHitFloor, kComfortPeak, and kComfortVelocity, so a recalibration
// only changes those constants.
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

// Mechanical crosstalk from one pad reaches the other pads. In the eight-pad
// recording it arrived 2..11 ms after the source attack with 4..17 percent of
// the source peak. Suppress a hit only when another pad accepted a stronger
// hit in the previous 20 ms and this hit is below 20 percent of the strongest
// such hit. Isolated soft taps and chords with comparable force pass. A
// deliberate chord note below 20 percent of the loudest note is suppressed.
inline constexpr uint32_t kCrosstalkWindowMs = 20;
inline constexpr uint16_t kCrosstalkRatioQ8 = 51;  // 0.1992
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

// One piezo input and the MIDI event it produces. The channel is one-based to
// match the text format, not the zero-based MIDI wire value. The routing table
// lives in include/pads.h so the physical layout can be remapped there.
struct PadConfig {
  uint8_t pin;
  uint8_t adcChannel;
  uint8_t midiChannel;
  uint8_t midiNote;
  uint16_t peakGainQ8;  // 256 is unity.
};

// Longest mock MIDI line:
// "midi,note_on,ch=10,note=38,velocity=127,peak=4095,time_us=" plus 20 digits
// and a newline. 128 bytes leaves room for the NUL and future fields.
inline constexpr std::size_t kMidiLineCapacity = 128;
// Banner plus one line per pad. Eight lines of at most 54 bytes plus the
// banner stay below 512, which also leaves room for a renamed field.
inline constexpr std::size_t kMidiHeaderCapacity = 512;

// Mock MIDI output. The firmware does not link a MIDI library yet, so the
// events go to serial as text. A formatter returns the number of bytes written
// and writes an empty string when the buffer is too small.
std::size_t formatMidiNoteOn(char *out, std::size_t capacity, uint8_t channel,
                             uint8_t note, uint8_t velocity, uint16_t peak,
                             uint64_t micros);
std::size_t formatMidiNoteOff(char *out, std::size_t capacity, uint8_t channel,
                              uint8_t note, uint64_t micros);
std::size_t formatMidiHeader(char *out, std::size_t capacity,
                             const PadConfig *pads, std::size_t padCount,
                             uint32_t padRateHz, uint32_t rowRateHz);

}  // namespace beatpad
