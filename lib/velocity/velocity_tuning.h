#pragma once

#include <cstddef>
#include <cstdint>

namespace beatpad {

// ---------------------------------------------------------------------------
// Response tuning. Edit this file, rebuild, and reflash to change the feel of
// the pads. The analysis behind the defaults is in docs/velocity.md.
//
// The values are calibration data for this board and these pads, not universal
// constants. Re-measure after changing a piezo, an amplifier, or the mounting.
// ---------------------------------------------------------------------------

// Detector thresholds. The raw value is a 12-bit ADC peak from one 1 ms row.
// In the captures:
//   idle noise:  0..40
//   hit peaks:   144..3419 (4 kHz captures, peak of four conversions per row)
//   attack rise: at least 100 counts in one 1 ms row
//
// push() starts a hit when the pad is armed, raw >= kHitFloor, and
// raw >= previousRaw + kAttackRise. Arming requires a row at or below
// kIdleCeiling, so kHitFloor is redundant while kAttackRise >= kHitFloor: the
// rise test is what rejects light attacks. If light taps are missed, lower
// kAttackRise first. Lower kHitFloor only when kAttackRise is below it.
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

// Velocity curve anchors. The curve interpolates with a square root between
// adjacent points, so the soft end gets more of the MIDI range than a straight
// line would give it. A corrected peak at or below the first anchor maps to
// that anchor's velocity.
//
// Defaults:
//   80   -> 15   softest detected hit (kHitFloor); below 15 a tap is often
//                inaudible on room speakers
//   200  -> 30   light tap, lifted out of the inaudible bottom
//   2100 -> 100  median peak of readings/real-world-use.csv
//   3400 -> 120  hardest comfortable tap; 7 steps of headroom below 127
//   4095 -> 127  ADC clip
//
// Tuning examples:
//   Soft taps still disappear: raise kCurveFloorVelocity or kCurveLowVelocity.
//   Average hits too quiet: raise kCurveMidVelocity, or lower kCurveMidPeak.
//   Too little difference between soft and hard: move the middle velocities
//   toward kComfortVelocity (compression).
//   Too easy to reach the loud end: lower kCurveMidVelocity or raise
//   kComfortPeak.
inline constexpr uint8_t kCurveFloorVelocity = 15;
inline constexpr uint16_t kCurveLowPeak = 200;
inline constexpr uint8_t kCurveLowVelocity = 30;
inline constexpr uint16_t kCurveMidPeak = 2100;
inline constexpr uint8_t kCurveMidVelocity = 100;
inline constexpr uint16_t kComfortPeak = 3400;
inline constexpr uint8_t kComfortVelocity = 120;

inline constexpr uint8_t kMaxVelocity = 127;
inline constexpr uint16_t kAdcMax = 4095;

struct VelocityPoint {
  uint16_t peak;
  uint8_t velocity;
};

inline constexpr VelocityPoint kVelocityCurve[] = {
    {kHitFloor, kCurveFloorVelocity},
    {kCurveLowPeak, kCurveLowVelocity},
    {kCurveMidPeak, kCurveMidVelocity},
    {kComfortPeak, kComfortVelocity},
    {kAdcMax, kMaxVelocity},
};
inline constexpr std::size_t kVelocityCurvePoints =
    sizeof(kVelocityCurve) / sizeof(kVelocityCurve[0]);

constexpr bool velocityCurveIsValid() {
  if (kVelocityCurvePoints < 2) {
    return false;
  }
  if (kVelocityCurve[0].peak != kHitFloor ||
      kVelocityCurve[0].velocity < 1) {
    return false;
  }
  if (kVelocityCurve[kVelocityCurvePoints - 1].peak != kAdcMax ||
      kVelocityCurve[kVelocityCurvePoints - 1].velocity != kMaxVelocity) {
    return false;
  }
  for (std::size_t i = 1; i < kVelocityCurvePoints; ++i) {
    if (kVelocityCurve[i].peak <= kVelocityCurve[i - 1].peak) {
      return false;
    }
    if (kVelocityCurve[i].velocity < kVelocityCurve[i - 1].velocity) {
      return false;
    }
    if (kVelocityCurve[i].velocity > kMaxVelocity) {
      return false;
    }
  }
  return true;
}
static_assert(velocityCurveIsValid(),
              "velocity curve peaks and velocities must increase");

static_assert(kHitFloor < kCurveLowPeak,
              "low anchor must be above the hit floor");
static_assert(kCurveLowPeak < kCurveMidPeak,
              "mid anchor must be above the low anchor");
static_assert(kCurveMidPeak < kComfortPeak,
              "comfort anchor must be above the mid anchor");
static_assert(kComfortPeak < kAdcMax,
              "comfort anchor must be below the ADC max");
static_assert(kCurveFloorVelocity < kCurveLowVelocity,
              "low anchor must be louder than the softest hit");
static_assert(kCurveLowVelocity < kCurveMidVelocity,
              "mid anchor must be louder than the low anchor");
static_assert(kCurveMidVelocity < kComfortVelocity,
              "comfort anchor must be louder than the mid anchor");
static_assert(kComfortVelocity < kMaxVelocity,
              "comfort velocity must leave headroom");
static_assert(kMaxVelocity - kComfortVelocity >= 6,
              "headroom must be at least 5 percent");
static_assert(kMaxVelocity - kComfortVelocity <= 13,
              "headroom must be at most 10 percent");

// Fixed-point gain scale for the per-pad sensitivity correction. 256 is
// unity; 492 is 1.923.
inline constexpr uint16_t kUnityGainQ8 = 256;

// Mechanical crosstalk from one pad reaches the other pads. In the eight-pad
// recording it arrived 2..11 ms after the source attack with 4..17 percent of
// the source peak. Suppress a hit only when another pad accepted a stronger
// hit in the previous 20 ms and this hit is below 20 percent of the strongest
// such hit. Isolated soft taps and chords with comparable force pass. A
// deliberate chord note below 20 percent of the loudest note is suppressed.
inline constexpr uint32_t kCrosstalkWindowMs = 20;
inline constexpr uint16_t kCrosstalkRatioQ8 = 51;  // 0.1992

}  // namespace beatpad
