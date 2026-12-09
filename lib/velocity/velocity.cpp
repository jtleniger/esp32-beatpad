#include "velocity.h"

namespace beatpad {
namespace {

// Integer square root by the classic bit-pair method. Keeping the velocity
// curve in integer math makes the host tests and the ESP32 build produce the
// same byte for every input.
uint32_t integerSqrt(uint32_t value) {
  uint32_t result = 0;
  uint32_t bit = 1u << 30;
  while (bit > value) {
    bit >>= 2;
  }
  while (bit != 0) {
    if (value >= result + bit) {
      value -= result + bit;
      result = (result >> 1) + bit;
    } else {
      result >>= 1;
    }
    bit >>= 2;
  }
  return result;
}

}  // namespace

uint8_t velocityFromPeak(uint16_t peak) {
  constexpr std::size_t last = kVelocityCurvePoints - 1;
  if (peak <= kVelocityCurve[0].peak) {
    return kVelocityCurve[0].velocity;
  }
  if (peak >= kVelocityCurve[last].peak) {
    return kVelocityCurve[last].velocity;
  }
  // Find the segment that contains the peak and spread its velocity range
  // over a square root of the normalized position. The root is 0..1000, so
  // one segment stays in 32-bit integer math.
  for (std::size_t i = 1; i < kVelocityCurvePoints; ++i) {
    const VelocityPoint &low = kVelocityCurve[i - 1];
    const VelocityPoint &high = kVelocityCurve[i];
    if (peak > high.peak) {
      continue;
    }
    const uint32_t scaled =
        static_cast<uint32_t>(peak - low.peak) * 1000000u /
        static_cast<uint32_t>(high.peak - low.peak);
    const uint32_t root = integerSqrt(scaled);
    const uint32_t velocity =
        low.velocity +
        (static_cast<uint32_t>(high.velocity - low.velocity) * root + 500u) /
            1000u;
    return static_cast<uint8_t>(velocity);
  }
  return kVelocityCurve[last].velocity;
}

uint16_t scalePeak(uint16_t peak, uint16_t gainQ8) {
  const uint32_t scaled =
      (static_cast<uint32_t>(peak) * gainQ8 + kUnityGainQ8 / 2u) /
      kUnityGainQ8;
  return scaled > kAdcMax ? kAdcMax : static_cast<uint16_t>(scaled);
}

bool CrosstalkFilter::accept(uint8_t pad, uint64_t micros, uint16_t peak) {
  uint16_t strongest = 0;
  for (std::size_t i = 0; i < kCrosstalkMaxPads; ++i) {
    if (i == pad || !recent_[i].valid) {
      continue;
    }
    // Hits arrive in time order, so the subtraction cannot wrap in practice.
    const uint64_t ageUs = micros - recent_[i].micros;
    if (ageUs > kCrosstalkWindowMs * 1000u) {
      continue;
    }
    if (recent_[i].peak > strongest) {
      strongest = recent_[i].peak;
    }
  }

  if (strongest != 0 && static_cast<uint32_t>(peak) * kUnityGainQ8 <
                            static_cast<uint32_t>(strongest) *
                                kCrosstalkRatioQ8) {
    return false;
  }

  recent_[pad] = {micros, peak, true};
  return true;
}

bool HitDetector::push(uint64_t micros, uint16_t raw, Hit &hit) {
  bool emitted = false;

  if (capturing_) {
    if (raw > peak_) {
      peak_ = raw;
    }
    // The trigger row is row 0. Rows 0..kPeakWindowMs-1 form the window.
    if (micros - captureStartUs_ >= (kPeakWindowMs - 1) * 1000u) {
      hit.micros = captureStartUs_;
      hit.peak = peak_;
      capturing_ = false;
      armed_ = false;
      lastHitUs_ = captureStartUs_;
      emitted = true;
    }
  } else {
    if (!armed_ && raw <= kIdleCeiling &&
        micros - lastHitUs_ >= kMinHitSpacingMs * 1000u) {
      armed_ = true;
    }
    if (armed_ && raw >= kHitFloor && raw >= previousRaw_ + kAttackRise) {
      capturing_ = true;
      captureStartUs_ = micros;
      peak_ = raw;
    }
  }

  previousRaw_ = raw;
  return emitted;
}

}  // namespace beatpad
