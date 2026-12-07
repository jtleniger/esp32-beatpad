// Beat pad firmware: piezo ADC to mock MIDI text.
//
// One task samples GPIO34 (ADC1 channel 6) at 4 kHz and pushes every
// conversion into a lock-free ring; the Arduino loop keeps the maximum of each
// 1 ms bucket, runs the hit detector on those rows, and writes one text line
// per note-on. The sampling and serial paths stay separate because
// Serial.write() blocks once the UART TX buffer is full, and a blocking write
// inside the sample loop would leave holes in the waveform.
//
// No MIDI library is linked yet. The lines are a readable stand-in for the
// final note-on and note-off messages:
//   midi,note_on,ch=10,note=38,velocity=96,peak=1234,time_us=1234000
//   midi,note_off,ch=10,note=38,velocity=0,time_us=1264000
#include <Arduino.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

#include <capture.h>
#include <pins.h>
#include <velocity.h>

namespace {

// 4 kHz conversions reduce to 1 ms peaks. Only hits go to the link now, so
// the text output is far below the 460.8 kbit/s limit. Raising the row rate
// still means rechecking the peak-window timing in velocity.h.
constexpr uint32_t kSampleRateHz = 4000;
constexpr uint32_t kRowRateHz = 1000;
constexpr uint32_t kSerialBaud = 460800;
constexpr int64_t kSamplePeriodUs = 1000000 / kSampleRateHz;
constexpr uint64_t kRowPeriodUs = 1000000 / kRowRateHz;
static_assert(kSamplePeriodUs > 0, "sample rate must be below 1 MHz");
static_assert(kRowPeriodUs > 0, "row rate must be below 1 MHz");
static_assert(kSampleRateHz % kRowRateHz == 0,
              "row rate must divide the sample rate");

// Mock MIDI target. Channel 10 is the General MIDI drum channel. Note 38 is
// the acoustic snare. The text label uses one-based channel numbers, which is
// the usual convention outside the wire format.
constexpr uint8_t kMidiChannel = 10;
constexpr uint8_t kMidiNote = 38;
// The detector emits a hit 6 ms after the attack. A 30 ms note leaves a gap
// before the next allowed hit at 40 ms, so a fast roll retriggers cleanly.
constexpr uint64_t kNoteOffDelayUs = 30000;

// ~256 ms of slack at 4 kHz. Covers a scheduler hiccup without hiding a writer
// that is permanently too slow (those become visible as overruns).
constexpr std::size_t kRingCapacity = 1024;
static_assert(kRingCapacity > 1, "ring needs at least two slots");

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

  char header[beatpad::kMidiHeaderCapacity];
  const std::size_t headerLength = beatpad::formatMidiHeader(
      header, sizeof(header), kPiezoPin, kMidiChannel, kMidiNote,
      kSampleRateHz, kRowRateHz);
  writeSerial(header, headerLength);

  // The sampler never blocks, so core 0's idle task would starve and trip the
  // task watchdog. Core 1 (the Arduino loop) keeps its watchdog.
  disableCore0WDT();
  xTaskCreatePinnedToCore(sampleTask, "piezo-adc", 4096, nullptr, 2, nullptr, 0);
}

void loop() {
  static beatpad::PeakRowBuilder rows(kRowPeriodUs);
  static beatpad::HitDetector detector;
  static bool noteOn = false;
  static uint64_t noteOffAtUs = 0;
  bool gotSamples = false;

  char line[beatpad::kMidiLineCapacity];
  beatpad::Sample sample;
  beatpad::Sample row;

  // Bounded drain: leaves room for the counter reports and for `loop()` to
  // return, even when the producer is faster than the link.
  for (std::size_t i = 0; i < kRingCapacity && gSamples.pop(sample); ++i) {
    gotSamples = true;
    if (!rows.push(sample, row)) {
      continue;
    }

    beatpad::Hit hit;
    if (!detector.push(row.micros, row.raw, hit)) {
      continue;
    }

    // Retrigger safety. The 40 ms hit gate normally leaves a gap, but a slow
    // serial write can still delay the scheduled note-off. Close the old note
    // first so a real MIDI port would never stack two note-ons.
    if (noteOn) {
      const std::size_t length = beatpad::formatMidiNoteOff(
          line, sizeof(line), kMidiChannel, kMidiNote, hit.micros);
      writeSerial(line, length);
      noteOn = false;
    }

    const std::size_t length = beatpad::formatMidiNoteOn(
        line, sizeof(line), kMidiChannel, kMidiNote, hit.velocity, hit.peak,
        hit.micros);
    writeSerial(line, length);
    noteOn = true;
    noteOffAtUs = hit.micros + kNoteOffDelayUs;
  }

  const uint64_t nowUs = static_cast<uint64_t>(esp_timer_get_time());
  if (noteOn && nowUs >= noteOffAtUs) {
    const std::size_t length = beatpad::formatMidiNoteOff(
        line, sizeof(line), kMidiChannel, kMidiNote, noteOffAtUs);
    writeSerial(line, length);
    noteOn = false;
  }

  const uint32_t overruns = gOverruns.load(std::memory_order_relaxed);
  static uint32_t reportedOverruns = 0;
  static uint64_t lastOverrunReportUs = 0;
  // One comment per second at most: once the link is behind, adding a line per
  // loop iteration would only make it worse. The total is cumulative.
  if (overruns != reportedOverruns &&
      (lastOverrunReportUs == 0 || nowUs - lastOverrunReportUs >= 1000000)) {
    char eventLine[beatpad::kEventLineCapacity];
    const std::size_t length = beatpad::formatOverrunLine(
        eventLine, sizeof(eventLine), overruns, nowUs);
    writeSerial(eventLine, length);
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
    char eventLine[beatpad::kEventLineCapacity];
    const std::size_t length = beatpad::formatMissedLine(
        eventLine, sizeof(eventLine), missed, nowUs);
    writeSerial(eventLine, length);
    reportedMissed = missed;
    lastMissedReportUs = nowUs;
  }

  // Only yield when there was nothing to do; with data pending, Serial.write
  // above already blocks and yields to the scheduler.
  if (!gotSamples) {
    delay(1);
  }
}
