// Peak piezo ADC recorder.
//
// One task samples GPIO34 (ADC1 channel 6) at 4 kHz and pushes every
// conversion into a lock-free ring; the Arduino loop keeps the maximum of each
// 1 ms bucket and sends one CSV row per bucket. Sampling fast catches the
// transient peak; sending slower keeps the serial link far below its limit.
// The split exists because Serial.write() blocks once the UART TX buffer is
// full, and a blocking write inside the sample loop would leave
// multi-millisecond holes in the waveform. No hit detection or velocity logic
// lives here: this firmware only records what the sensor saw.
#include <Arduino.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

#include <capture.h>
#include <pins.h>

namespace {

// 4 kHz conversions reduce to 1 ms peaks: about 17 bytes per row at 1000 rows
// per second is ~17 kB/s, or ~170 kbit/s of the 460.8 kbit/s link. Raising the
// row rate or the baud means rechecking this budget; see README.md.
constexpr uint32_t kSampleRateHz = 4000;
constexpr uint32_t kRowRateHz = 1000;
constexpr uint32_t kSerialBaud = 460800;
constexpr int64_t kSamplePeriodUs = 1000000 / kSampleRateHz;
constexpr uint64_t kRowPeriodUs = 1000000 / kRowRateHz;
static_assert(kSamplePeriodUs > 0, "sample rate must be below 1 MHz");
static_assert(kRowPeriodUs > 0, "row rate must be below 1 MHz");
static_assert(kSampleRateHz % kRowRateHz == 0,
              "row rate must divide the sample rate");

// ~256 ms of slack at 4 kHz. Covers a scheduler hiccup without hiding a writer
// that is permanently too slow (those become visible as overruns).
constexpr std::size_t kRingCapacity = 1024;
static_assert(kRingCapacity > 1, "ring needs at least two slots");

// Keep one serial write short so the loop can service the counters and so a
// partial line never straddles two writes.
constexpr std::size_t kWriteBatchCapacity = 512;

beatpad::SampleRing<kRingCapacity> gSamples;
std::atomic<uint32_t> gOverruns{0};
std::atomic<uint32_t> gMissedPeriods{0};

void sampleTask(void *) {
  // Pace on the 64-bit boot clock; uint32 micros() wraps after ~71 minutes.
  int64_t next = esp_timer_get_time();
  for (;;) {
    const int64_t now = esp_timer_get_time();
    if (now < next) {
      continue;
    }

    const uint16_t raw = static_cast<uint16_t>(analogRead(kPiezoPin));
    const uint64_t stamp = static_cast<uint64_t>(esp_timer_get_time());
    if (!gSamples.push({stamp, raw})) {
      // The consumer is behind. Drop rather than block: a late sample is worth
      // less than the next one for transient analysis.
      gOverruns.fetch_add(1, std::memory_order_relaxed);
    }

    next += kSamplePeriodUs;
    const int64_t after = esp_timer_get_time();
    const int64_t behind = after - next;
    if (behind >= kSamplePeriodUs) {
      // analogRead() or the scheduler already cost more than a whole period;
      // report the skipped periods and rebase instead of sprinting to catch up
      // (which would burst samples).
      gMissedPeriods.fetch_add(static_cast<uint32_t>(behind / kSamplePeriodUs),
                               std::memory_order_relaxed);
      next = after;
    }
  }
}

void writeSerial(const char *data, std::size_t length) {
  if (length != 0) {
    Serial.write(reinterpret_cast<const uint8_t *>(data), length);
  }
}

}  // namespace

void setup() {
  Serial.begin(kSerialBaud);
  analogReadResolution(12);
  analogSetAttenuation(ADC_11db);  // ~0..3.1 V full scale
  pinMode(kPiezoPin, INPUT);

  char header[beatpad::kHeaderCapacity];
  const std::size_t headerLength = beatpad::formatCaptureHeader(
      header, sizeof(header), kPiezoPin, kPiezoAdcChannel, kSampleRateHz,
      kRowRateHz);
  writeSerial(header, headerLength);

  // The sampler never blocks, so core 0's idle task would starve and trip the
  // task watchdog. Core 1 (the Arduino loop) keeps its watchdog.
  disableCore0WDT();
  xTaskCreatePinnedToCore(sampleTask, "piezo-adc", 4096, nullptr, 2, nullptr, 0);
}

void loop() {
  static char batch[kWriteBatchCapacity];
  static beatpad::PeakRowBuilder rows(kRowPeriodUs);
  std::size_t used = 0;
  bool gotSamples = false;

  // Bounded drain: leaves room for the counter reports and for `loop()` to
  // return, even when the producer is faster than the link.
  beatpad::Sample sample;
  beatpad::Sample row;
  for (std::size_t i = 0; i < kRingCapacity && gSamples.pop(sample); ++i) {
    gotSamples = true;
    if (!rows.push(sample, row)) {
      continue;
    }
    // The previous bucket is complete. Emit its peak with the bucket's start
    // time, so row timestamps stay on an exact 1 ms grid.
    if (sizeof(batch) - used < beatpad::kSampleLineCapacity) {
      writeSerial(batch, used);
      used = 0;
    }
    used += beatpad::formatSampleLine(batch + used, sizeof(batch) - used, row);
  }
  writeSerial(batch, used);

  const uint64_t nowUs = static_cast<uint64_t>(esp_timer_get_time());
  const uint32_t overruns = gOverruns.load(std::memory_order_relaxed);
  static uint32_t reportedOverruns = 0;
  static uint64_t lastOverrunReportUs = 0;
  // One comment per second at most: once the link is behind, adding a line per
  // loop iteration would only make it worse. The total is cumulative.
  if (overruns != reportedOverruns &&
      (lastOverrunReportUs == 0 || nowUs - lastOverrunReportUs >= 1000000)) {
    char line[beatpad::kEventLineCapacity];
    const std::size_t length =
        beatpad::formatOverrunLine(line, sizeof(line), overruns, nowUs);
    writeSerial(line, length);
    reportedOverruns = overruns;
    lastOverrunReportUs = nowUs;
  }

  const uint32_t missed = gMissedPeriods.load(std::memory_order_relaxed);
  static uint32_t reportedMissed = 0;
  static uint64_t lastMissedReportUs = 0;
  // A rising missed count means the sampler itself lost time, not the link.
  // That distinction tells a rerecording whether to fix the firmware or the
  // serial path.
  if (missed != reportedMissed &&
      (lastMissedReportUs == 0 || nowUs - lastMissedReportUs >= 1000000)) {
    char line[beatpad::kEventLineCapacity];
    const std::size_t length =
        beatpad::formatMissedLine(line, sizeof(line), missed, nowUs);
    writeSerial(line, length);
    reportedMissed = missed;
    lastMissedReportUs = nowUs;
  }

  // Only yield when there was nothing to do; with data pending, Serial.write
  // above already blocks and yields to the scheduler.
  if (!gotSamples) {
    delay(1);
  }
}
