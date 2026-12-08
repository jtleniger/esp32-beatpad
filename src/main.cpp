// Beat pad firmware: eight piezo ADC inputs to framed MIDI over serial.
//
// One task scans the pads in a fixed rotation, converting each input at 1 kHz
// (8 kHz aggregate). Every conversion is stamped and pushed into a lock-free
// ring. The Arduino loop routes each sample to its pad's 1 ms peak row builder
// and hit detector, then writes one framed note-on message per hit and a
// framed note-off message 30 ms later. Sampling and serial paths stay separate
// because Serial.write() blocks once the UART TX buffer is full, and a
// blocking write inside the sample loop would leave holes in the other pads'
// waveforms.
//
// The GPIO, ADC channel, MIDI channel, and note for each input live in
// include/pads.h. The frame format is in lib/protocol/protocol.h and
// docs/serial-protocol.md.
#include <Arduino.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>

#include <capture.h>
#include <pads.h>
#include <protocol.h>
#include <velocity.h>

namespace {

// Each input gets one conversion per 1 ms row; the eight conversions are
// interleaved on a 125 us slot. One analogRead() must finish inside that slot,
// otherwise the missed counter reports the shortfall. The detector still runs
// on the same 1 ms grid, but a row now holds one conversion instead of the
// peak of four, so a very fast attack can read slightly below its true peak.
constexpr uint32_t kPadSampleRateHz = 1000;
constexpr uint32_t kAdcSampleRateHz = kPadSampleRateHz * beatpad::kPadCount;
constexpr uint32_t kRowRateHz = 1000;
constexpr uint32_t kSerialBaud = 460800;
constexpr int64_t kSlotPeriodUs = 1000000 / kAdcSampleRateHz;
constexpr uint64_t kRowPeriodUs = 1000000 / kRowRateHz;
static_assert(kSlotPeriodUs > 0, "aggregate sample rate must be below 1 MHz");
static_assert(kRowPeriodUs > 0, "row rate must be below 1 MHz");
static_assert(1000000 % kAdcSampleRateHz == 0,
              "slot period must be exact in microseconds");
static_assert(1000000 % kRowRateHz == 0,
              "row period must be exact in microseconds");
static_assert(kPadSampleRateHz == kRowRateHz,
              "one pad conversion should fill one 1 ms row");

// The detector emits a hit 6 ms after the attack. A 30 ms note leaves a gap
// before the next allowed hit at 40 ms, so a fast roll retriggers cleanly.
constexpr uint64_t kNoteOffDelayUs = 30000;

// ~256 ms of slack at 8 kHz aggregate. Covers a scheduler hiccup without
// hiding a writer that is permanently too slow (those become visible as
// overruns).
constexpr std::size_t kRingCapacity = 2048;
static_assert(kRingCapacity > 1, "ring needs at least two slots");

beatpad::SampleRing<kRingCapacity> gSamples;
beatpad::CrosstalkFilter gCrosstalk;
std::atomic<uint32_t> gOverruns{0};
std::atomic<uint32_t> gMissedPeriods{0};

struct PadState {
  beatpad::PeakRowBuilder rows{kRowPeriodUs};
  beatpad::HitDetector detector;
  bool noteOn = false;
  uint64_t noteOffAtUs = 0;
};

void sampleTask(void *) {
  // Pace on the 64-bit boot clock; uint32 micros() wraps after ~71 minutes.
  int64_t next = esp_timer_get_time();
  std::size_t pad = 0;
  for (;;) {
    const int64_t now = esp_timer_get_time();
    if (now < next) {
      continue;
    }

    const beatpad::PadConfig &config = beatpad::kPads[pad];
    const uint16_t raw = static_cast<uint16_t>(analogRead(config.pin));
    const uint64_t stamp = static_cast<uint64_t>(esp_timer_get_time());
    if (!gSamples.push({stamp, raw, static_cast<uint8_t>(pad)})) {
      // The consumer is behind. Drop rather than block: a late sample is worth
      // less than the next one for transient analysis.
      gOverruns.fetch_add(1, std::memory_order_relaxed);
    }

    pad = (pad + 1) % beatpad::kPadCount;
    next += kSlotPeriodUs;
    const int64_t after = esp_timer_get_time();
    const int64_t behind = after - next;
    if (behind >= kSlotPeriodUs) {
      // analogRead() or the scheduler already cost more than a whole slot;
      // report the skipped slots and rebase instead of sprinting to catch up
      // (which would burst samples).
      gMissedPeriods.fetch_add(static_cast<uint32_t>(behind / kSlotPeriodUs),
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

void writeLog(const char *text) {
  char frame[beatpad::kSerialMaxFrameSize];
  const std::size_t length =
      beatpad::formatLogFrame(frame, sizeof(frame), text);
  writeSerial(frame, length);
}

}  // namespace

void setup() {
  Serial.begin(kSerialBaud);
  analogReadResolution(12);
  for (std::size_t i = 0; i < beatpad::kPadCount; ++i) {
    const uint8_t pin = beatpad::kPads[i].pin;
    analogSetPinAttenuation(pin, ADC_11db);  // ~0..3.1 V full scale
    pinMode(pin, INPUT);
  }

  // The boot log uses the same frames as note events, so a host parser never
  // has to switch between text and binary input.
  writeLog("beatpad serial v1");
  char text[beatpad::kSerialMaxPayload + 1];
  int length = snprintf(text, sizeof(text), "pads=%u,channel=%u,row_hz=%u",
                        static_cast<unsigned>(beatpad::kPadCount),
                        static_cast<unsigned>(beatpad::kMidiChannel),
                        static_cast<unsigned>(kRowRateHz));
  if (length > 0 &&
      static_cast<std::size_t>(length) <= beatpad::kSerialMaxPayload) {
    writeLog(text);
  }
  for (std::size_t i = 0; i < beatpad::kPadCount; ++i) {
    const beatpad::PadConfig &config = beatpad::kPads[i];
    length = snprintf(text, sizeof(text),
                      "pad=%u,pin=%u,adc_ch=%u,note=%u,gain_q8=%u",
                      static_cast<unsigned>(i),
                      static_cast<unsigned>(config.pin),
                      static_cast<unsigned>(config.adcChannel),
                      static_cast<unsigned>(config.midiNote),
                      static_cast<unsigned>(config.peakGainQ8));
    if (length > 0 &&
        static_cast<std::size_t>(length) <= beatpad::kSerialMaxPayload) {
      writeLog(text);
    }
  }

  // The sampler never blocks, so core 0's idle task would starve and trip the
  // task watchdog. Core 1 (the Arduino loop) keeps its watchdog.
  disableCore0WDT();
  xTaskCreatePinnedToCore(sampleTask, "piezo-adc", 4096, nullptr, 2, nullptr, 0);
}

void loop() {
  static PadState pads[beatpad::kPadCount];
  bool gotSamples = false;

  char line[beatpad::kMidiFrameCapacity];
  beatpad::Sample sample;
  beatpad::Sample row;

  // Bounded drain: leaves room for the counter reports and for `loop()` to
  // return, even when the producer is faster than the link.
  for (std::size_t i = 0; i < kRingCapacity && gSamples.pop(sample); ++i) {
    gotSamples = true;
    PadState &state = pads[sample.pad];
    if (!state.rows.push(sample, row)) {
      continue;
    }

    beatpad::Hit hit;
    if (!state.detector.push(row.micros, row.raw, hit)) {
      continue;
    }

    const beatpad::PadConfig &config = beatpad::kPads[sample.pad];
    const uint16_t calibratedPeak =
        beatpad::scalePeak(hit.peak, config.peakGainQ8);
    if (!gCrosstalk.accept(sample.pad, hit.micros, calibratedPeak)) {
      continue;
    }
    const uint8_t velocity = beatpad::velocityFromPeak(calibratedPeak);

    // Retrigger safety. The 40 ms hit gate normally leaves a gap, but a slow
    // serial write can still delay the scheduled note-off. Close the old note
    // first so a MIDI receiver never sees two note-ons for one note.
    if (state.noteOn) {
      const std::size_t length = beatpad::formatMidiNoteOffFrame(
          line, sizeof(line), beatpad::kMidiChannel, config.midiNote);
      writeSerial(line, length);
      state.noteOn = false;
    }

    const std::size_t length = beatpad::formatMidiNoteOnFrame(
        line, sizeof(line), beatpad::kMidiChannel, config.midiNote, velocity);
    writeSerial(line, length);
    state.noteOn = true;
    state.noteOffAtUs = hit.micros + kNoteOffDelayUs;
  }

  const uint64_t nowUs = static_cast<uint64_t>(esp_timer_get_time());
  for (std::size_t i = 0; i < beatpad::kPadCount; ++i) {
    PadState &state = pads[i];
    if (!state.noteOn || nowUs < state.noteOffAtUs) {
      continue;
    }
    const beatpad::PadConfig &config = beatpad::kPads[i];
    const std::size_t length = beatpad::formatMidiNoteOffFrame(
        line, sizeof(line), beatpad::kMidiChannel, config.midiNote);
    writeSerial(line, length);
    state.noteOn = false;
  }

  const uint32_t overruns = gOverruns.load(std::memory_order_relaxed);
  static uint32_t reportedOverruns = 0;
  static uint64_t lastOverrunReportUs = 0;
  // One log frame per second at most: once the link is behind, adding a frame
  // per loop iteration would only make it worse. The total is cumulative.
  if (overruns != reportedOverruns &&
      (lastOverrunReportUs == 0 || nowUs - lastOverrunReportUs >= 1000000)) {
    char eventFrame[beatpad::kSerialMaxFrameSize];
    const std::size_t length = beatpad::formatOverrunFrame(
        eventFrame, sizeof(eventFrame), overruns, nowUs);
    writeSerial(eventFrame, length);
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
    char eventFrame[beatpad::kSerialMaxFrameSize];
    const std::size_t length = beatpad::formatMissedFrame(
        eventFrame, sizeof(eventFrame), missed, nowUs);
    writeSerial(eventFrame, length);
    reportedMissed = missed;
    lastMissedReportUs = nowUs;
  }

  // Only yield when there was nothing to do; with data pending, Serial.write
  // above already blocks and yields to the scheduler.
  if (!gotSamples) {
    delay(1);
  }
}
