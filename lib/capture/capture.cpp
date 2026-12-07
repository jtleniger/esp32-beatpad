#include "capture.h"

namespace beatpad {
namespace {

// Bounded decimal writer. The hot path runs once per ADC sample, so it avoids
// printf: a 4 kHz stream should not spend its time parsing format strings.
class Buffer {
 public:
  Buffer(char *data, std::size_t capacity)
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

  // Two uppercase hex digits, used for the trailing CRC-8.
  void hex8(uint8_t value) {
    static const char kDigits[] = "0123456789ABCDEF";
    put(kDigits[value >> 4]);
    put(kDigits[value & 0x0F]);
  }

  std::size_t size() const { return size_; }

  void uint64(uint64_t value) {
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

  // Terminates the string (when there is room) and returns its length. On
  // overflow the buffer is reset to the empty string: a partial CSV row is
  // worse than a visible failure.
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

uint8_t crc8(const char *data, std::size_t length) {
  uint8_t crc = 0;
  for (std::size_t i = 0; i < length; ++i) {
    crc ^= static_cast<uint8_t>(data[i]);
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc & 0x80) ? static_cast<uint8_t>((crc << 1) ^ 0x07)
                         : static_cast<uint8_t>(crc << 1);
    }
  }
  return crc;
}

std::size_t formatSampleLine(char *out, std::size_t capacity,
                             const Sample &sample) {
  Buffer buffer(out, capacity);
  buffer.uint64(sample.micros);
  buffer.put(',');
  buffer.uint64(sample.raw);
  // Checksum covers only the payload, not the separator or the text itself.
  const uint8_t checksum = crc8(out, buffer.size());
  buffer.put(',');
  buffer.hex8(checksum);
  buffer.put('\n');
  return buffer.finish();
}

std::size_t formatOverrunLine(char *out, std::size_t capacity,
                              uint32_t totalOverruns, uint64_t micros) {
  Buffer buffer(out, capacity);
  buffer.text("# overrun,total=");
  buffer.uint64(totalOverruns);
  buffer.text(",time_us=");
  buffer.uint64(micros);
  buffer.put('\n');
  return buffer.finish();
}

std::size_t formatMissedLine(char *out, std::size_t capacity,
                             uint32_t totalMissedPeriods, uint64_t micros) {
  Buffer buffer(out, capacity);
  buffer.text("# missed,total=");
  buffer.uint64(totalMissedPeriods);
  buffer.text(",time_us=");
  buffer.uint64(micros);
  buffer.put('\n');
  return buffer.finish();
}

std::size_t formatCaptureHeader(char *out, std::size_t capacity, uint8_t pin,
                                uint8_t adcChannel, uint32_t sampleRateHz,
                                uint32_t rowRateHz) {
  Buffer buffer(out, capacity);
  buffer.text("# beatpad peak-hold ADC capture v2\n");
  buffer.text("# pin=");
  buffer.uint64(pin);
  buffer.text(",adc_channel=");
  buffer.uint64(adcChannel);
  buffer.text(",rate_hz=");
  buffer.uint64(sampleRateHz);
  buffer.text(",row_hz=");
  buffer.uint64(rowRateHz);
  buffer.text(",resolution=12\n");
  buffer.text("# columns=time_us,raw,crc8\n");
  return buffer.finish();
}

}  // namespace beatpad
