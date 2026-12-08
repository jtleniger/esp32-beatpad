#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace beatpad {

// One ADC conversion, stamped with esp_timer_get_time() right after it
// completes. `micros` is microseconds since boot and does not wrap at 32 bits,
// so a recording stays unambiguous past the ~71 minute uint32 micros rollover.
// The firmware samples at 4 kHz but transmits the maximum of each 1 ms bucket,
// so one transmitted row keeps the true peak of every four conversions.
struct Sample {
  uint64_t micros;
  uint16_t raw;
  // Piezo input index. Zero for the raw-capture path and tests that predate
  // the multi-pad firmware; the ring carries it so a dropped sample cannot
  // shift the round-robin assignment seen by the consumer.
  uint8_t pad = 0;
};

// Reduces a fast sample stream to one row per time bucket, keeping the largest
// raw value in each bucket. The bucket timestamp is its start, so row
// timestamps stay on an exact grid even when the sampler is jittery. A bucket
// is only emitted once a later bucket starts; the newest one stays pending so
// it can collect all of its samples.
class PeakRowBuilder {
 public:
  explicit PeakRowBuilder(uint64_t bucketUs) : bucketUs_(bucketUs) {}

  // Feed one sample in time order. Returns true and fills `row` when the
  // previous bucket is complete.
  bool push(const Sample &sample, Sample &row) {
    const uint64_t start = (sample.micros / bucketUs_) * bucketUs_;
    if (!open_) {
      open_ = true;
      start_ = start;
      peak_ = sample.raw;
      return false;
    }
    if (start == start_) {
      if (sample.raw > peak_) {
        peak_ = sample.raw;
      }
      return false;
    }
    row = {start_, peak_};
    start_ = start;
    peak_ = sample.raw;
    return true;
  }

  bool pending() const { return open_; }

 private:
  uint64_t bucketUs_;
  bool open_ = false;
  uint64_t start_ = 0;
  uint16_t peak_ = 0;
};

// Single-producer/single-consumer ring. The sampling task is the only producer
// and the serial writer is the only consumer; head/tail publication uses
// acquire/release so no lock is needed. One slot is always left empty, so a
// ring of kCapacity holds kCapacity - 1 samples.
template <std::size_t kCapacity>
class SampleRing {
 public:
  static_assert(kCapacity >= 2, "a ring needs room for one sample plus the gap");

  // Producer side. Returns false when the consumer has fallen behind; the
  // caller counts that as an overrun instead of blocking the ADC.
  bool push(const Sample &sample) {
    const std::size_t head = head_.load(std::memory_order_relaxed);
    const std::size_t next = (head + 1) % kCapacity;
    if (next == tail_.load(std::memory_order_acquire)) {
      return false;
    }
    buffer_[head] = sample;
    head_.store(next, std::memory_order_release);
    return true;
  }

  // Consumer side. Leaves `sample` untouched and returns false when empty.
  bool pop(Sample &sample) {
    const std::size_t tail = tail_.load(std::memory_order_relaxed);
    if (tail == head_.load(std::memory_order_acquire)) {
      return false;
    }
    sample = buffer_[tail];
    tail_.store((tail + 1) % kCapacity, std::memory_order_release);
    return true;
  }

  bool empty() const {
    return tail_.load(std::memory_order_acquire) ==
           head_.load(std::memory_order_acquire);
  }

  bool full() const {
    const std::size_t head = head_.load(std::memory_order_acquire);
    return (head + 1) % kCapacity == tail_.load(std::memory_order_acquire);
  }

  // Approximate under concurrency; exact when quiescent (the tests rely on the
  // latter). Never exceeds kCapacity - 1.
  std::size_t size() const {
    const std::size_t head = head_.load(std::memory_order_acquire);
    const std::size_t tail = tail_.load(std::memory_order_acquire);
    return (head + kCapacity - tail) % kCapacity;
  }

 private:
  Sample buffer_[kCapacity]{};
  std::atomic<std::size_t> head_{0};
  std::atomic<std::size_t> tail_{0};
};

// Largest `<time_us>,<raw>,<crc8>` row is 20 digits + comma + 4 digits +
// comma + 2 hex digits + newline, so 32 bytes also leaves room for the NUL and
// stays cheap to reason about.
constexpr std::size_t kSampleLineCapacity = 32;
// Largest `# missed,total=4294967295,time_us=18446744073709551615` row.
constexpr std::size_t kEventLineCapacity = 64;
// The three-line boot banner below, with headroom for future fields.
constexpr std::size_t kHeaderCapacity = 160;

// CRC-8 (polynomial 0x07, initial value 0x00, no reflection, no final XOR)
// over the row payload `time_us,raw`. The recorder rejects rows whose trailing
// checksum does not match, turning silent character corruption into a counted
// error instead of a plausible but wrong sample.
uint8_t crc8(const char *data, std::size_t length);

// The recording format is one CSV row per 1 ms peak plus `#` comment lines:
//   time_us,raw,crc8
// A formatter returns the number of bytes written (excluding the terminating
// NUL) and writes an empty string when the buffer is too small.
std::size_t formatSampleLine(char *out, std::size_t capacity,
                             const Sample &sample);
std::size_t formatOverrunLine(char *out, std::size_t capacity,
                              uint32_t totalOverruns, uint64_t micros);
std::size_t formatMissedLine(char *out, std::size_t capacity,
                             uint32_t totalMissedPeriods, uint64_t micros);
std::size_t formatCaptureHeader(char *out, std::size_t capacity, uint8_t pin,
                                uint8_t adcChannel, uint32_t sampleRateHz,
                                uint32_t rowRateHz);

}  // namespace beatpad
