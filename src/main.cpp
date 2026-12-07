// Raw piezo ADC recorder.
//
// One task samples GPIO34 (ADC1 channel 6) at a steady rate and pushes every
// conversion into a lock-free ring; the Arduino loop drains the ring to USB
// serial as CSV. The split exists because Serial.write() blocks once the UART
// TX buffer is full, and a blocking write inside the sample loop would leave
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

// 4 kHz leaves headroom at 921600 baud: a typical `<time_us>,<raw>` row costs
// ~160 kbit/s per kHz once UART start/stop bits are counted. Raise the rate and
// the baud together, or expect the overrun counter to climb.
constexpr uint32_t kSampleRateHz = 4000;
constexpr int64_t kSamplePeriodUs = 1000000 / kSampleRateHz;
static_assert(kSamplePeriodUs > 0, "sample rate must be below 1 MHz");

// ~256 ms of slack at 4 kHz. Covers a scheduler hiccup without hiding a writer
// that is permanently too slow (those become visible as overruns).
constexpr std::size_t kRingCapacity = 1024;
static_assert(kRingCapacity > 1, "ring needs at least two slots");

// Keep one serial write short so the loop can service the overrun counter and
// so a partial line never straddles two writes.
constexpr std::size_t kWriteBatchCapacity = 512;

beatpad::SampleRing<kRingCapacity> gSamples;
std::atomic<uint32_t> gOverruns{0};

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
    if (after - next >= kSamplePeriodUs) {
      // analogRead() or the scheduler already cost more than a whole period;
      // rebase instead of sprinting to catch up (which would burst samples).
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
  Serial.begin(921600);
  analogReadResolution(12);
  analogSetAttenuation(ADC_11db);  // ~0..3.1 V full scale
  pinMode(kPiezoPin, INPUT);

  char header[beatpad::kHeaderCapacity];
  const std::size_t headerLength = beatpad::formatCaptureHeader(
      header, sizeof(header), kPiezoPin, kPiezoAdcChannel, kSampleRateHz);
  writeSerial(header, headerLength);

  // The sampler never blocks, so core 0's idle task would starve and trip the
  // task watchdog. Core 1 (the Arduino loop) keeps its watchdog.
  disableCore0WDT();
  xTaskCreatePinnedToCore(sampleTask, "piezo-adc", 4096, nullptr, 2, nullptr, 0);
}

void loop() {
  static char batch[kWriteBatchCapacity];
  std::size_t used = 0;
  bool gotSamples = false;

  // Bounded drain: leaves room for the overrun report and for `loop()` to
  // return, even when the producer is faster than the link.
  beatpad::Sample sample;
  for (std::size_t i = 0; i < kRingCapacity && gSamples.pop(sample); ++i) {
    gotSamples = true;
    used += beatpad::formatSampleLine(batch + used, sizeof(batch) - used,
                                      sample);
    if (used > sizeof(batch) - beatpad::kSampleLineCapacity) {
      writeSerial(batch, used);
      used = 0;
    }
  }
  writeSerial(batch, used);

  const uint32_t overruns = gOverruns.load(std::memory_order_relaxed);
  static uint32_t reportedOverruns = 0;
  static uint64_t lastOverrunReportUs = 0;
  const uint64_t nowUs = static_cast<uint64_t>(esp_timer_get_time());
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

  // Only yield when there was nothing to do; with data pending, Serial.write
  // above already blocks and yields to the scheduler.
  if (!gotSamples) {
    delay(1);
  }
}
