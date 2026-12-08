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

// Bounded text writer. It mirrors the capture formatter: on overflow the
// buffer becomes an empty string, so a partial line never reaches the link.
class LineBuffer {
 public:
  LineBuffer(char *data, std::size_t capacity)
      : data_(data), capacity_(capacity), size_(0), overflow_(false) {
    if (capacity_ > 0) {
      data_[0] = '\0';
    }
  }

  void put(char c) {
    if (size_ + 1 < capacity_) {
      data_[size_++] = c;
    } else {
      overflow_ = true;
    }
  }

  void text(const char *text) {
    while (*text != '\0') {
      put(*text++);
    }
  }

  void number(uint64_t value) {
    char digits[20];
    std::size_t count = 0;
    do {
      digits[count++] = static_cast<char>('0' + value % 10);
      value /= 10;
    } while (value != 0);
    while (count > 0) {
      put(digits[--count]);
    }
  }

  std::size_t finish() {
    if (capacity_ == 0) {
      return 0;
    }
    if (overflow_) {
      data_[0] = '\0';
      return 0;
    }
    data_[size_] = '\0';
    return size_;
  }

 private:
  char *data_;
  std::size_t capacity_;
  std::size_t size_;
  bool overflow_;
};

}  // namespace

uint8_t velocityFromPeak(uint16_t peak) {
  if (peak <= kHitFloor) {
    return 1;
  }
  // Scale the part above the floor to 0..1,000,000, take the square root to
  // get 0..~1100, and spread kComfortVelocity - 1 steps over 0..1000. Peaks
  // above kComfortPeak keep increasing until the clamp at 127.
  constexpr uint32_t kSpan = kComfortPeak - kHitFloor;
  const uint32_t scaled =
      static_cast<uint32_t>(peak - kHitFloor) * 1000000u / kSpan;
  const uint32_t root = integerSqrt(scaled);
  const uint32_t velocity =
      1u + (static_cast<uint32_t>(kComfortVelocity - 1) * root + 500u) / 1000u;
  return velocity > kMaxVelocity ? kMaxVelocity
                                 : static_cast<uint8_t>(velocity);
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

std::size_t formatMidiNoteOn(char *out, std::size_t capacity, uint8_t channel,
                             uint8_t note, uint8_t velocity, uint16_t peak,
                             uint64_t micros) {
  LineBuffer buffer(out, capacity);
  buffer.text("midi,note_on,ch=");
  buffer.number(channel);
  buffer.text(",note=");
  buffer.number(note);
  buffer.text(",velocity=");
  buffer.number(velocity);
  buffer.text(",peak=");
  buffer.number(peak);
  buffer.text(",time_us=");
  buffer.number(micros);
  buffer.put('\n');
  return buffer.finish();
}

std::size_t formatMidiNoteOff(char *out, std::size_t capacity, uint8_t channel,
                              uint8_t note, uint64_t micros) {
  LineBuffer buffer(out, capacity);
  buffer.text("midi,note_off,ch=");
  buffer.number(channel);
  buffer.text(",note=");
  buffer.number(note);
  buffer.text(",velocity=0,time_us=");
  buffer.number(micros);
  buffer.put('\n');
  return buffer.finish();
}

std::size_t formatMidiHeader(char *out, std::size_t capacity,
                             const PadConfig *pads, std::size_t padCount,
                             uint32_t padRateHz, uint32_t rowRateHz) {
  LineBuffer buffer(out, capacity);
  buffer.text("# beatpad midi mock v2\n# pads=");
  buffer.number(padCount);
  buffer.text(",rate_hz=");
  buffer.number(padRateHz);
  buffer.text(",row_hz=");
  buffer.number(rowRateHz);
  for (std::size_t i = 0; i < padCount; ++i) {
    buffer.text("\n# pad=");
    buffer.number(i);
    buffer.text(",pin=");
    buffer.number(pads[i].pin);
    buffer.text(",adc_ch=");
    buffer.number(pads[i].adcChannel);
    buffer.text(",channel=");
    buffer.number(pads[i].midiChannel);
    buffer.text(",note=");
    buffer.number(pads[i].midiNote);
    buffer.text(",gain_q8=");
    buffer.number(pads[i].peakGainQ8);
  }
  buffer.put('\n');
  return buffer.finish();
}

}  // namespace beatpad
