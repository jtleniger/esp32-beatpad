// velocity.h tests: hit detection through the 1 kHz row stream, the velocity
// curve, the per-pad gain correction, and the crosstalk filter.
#include <pads.h>
#include <velocity.h>
#include <unity.h>

#include <cstdint>

namespace {

// Feed one row and return whether it completed a hit.
bool pushRow(beatpad::HitDetector &detector, uint64_t micros, uint16_t raw,
             beatpad::Hit &hit) {
  return detector.push(micros, raw, hit);
}

}  // namespace

extern "C" void setUp(void) {}
extern "C" void tearDown(void) {}

void testVelocityFloorAndHeadroom() {
  // The softest detected hit maps to velocity 15, not 1. A velocity of 1 to
  // 10 is effectively silent on room speakers, which is why light taps
  // disappeared before this curve.
  TEST_ASSERT_EQUAL_UINT8(15, beatpad::velocityFromPeak(0));
  TEST_ASSERT_EQUAL_UINT8(15, beatpad::velocityFromPeak(beatpad::kHitFloor));
  TEST_ASSERT_EQUAL_UINT8(121, beatpad::velocityFromPeak(3419));
  TEST_ASSERT_EQUAL_UINT8(127, beatpad::velocityFromPeak(4095));
  // The hardest comfortable tap keeps 7 of 127 MIDI steps, which is 5.5
  // percent of the velocity range.
  TEST_ASSERT_GREATER_OR_EQUAL_UINT8(5, beatpad::kMaxVelocity -
                                           beatpad::kComfortVelocity);
}

void testVelocityCurveAnchors() {
  TEST_ASSERT_EQUAL_UINT8(
      30, beatpad::velocityFromPeak(beatpad::kCurveLowPeak));
  TEST_ASSERT_EQUAL_UINT8(
      100, beatpad::velocityFromPeak(beatpad::kCurveMidPeak));
  TEST_ASSERT_EQUAL_UINT8(
      120, beatpad::velocityFromPeak(beatpad::kComfortPeak));
}

void testVelocityCurveKnownPoints() {
  TEST_ASSERT_EQUAL_UINT8(28, beatpad::velocityFromPeak(166));
  TEST_ASSERT_EQUAL_UINT8(63, beatpad::velocityFromPeak(625));
  TEST_ASSERT_EQUAL_UINT8(87, beatpad::velocityFromPeak(1477));
  TEST_ASSERT_EQUAL_UINT8(113, beatpad::velocityFromPeak(2689));
  TEST_ASSERT_EQUAL_UINT8(117, beatpad::velocityFromPeak(3055));
}

void testVelocityIsMonotonic() {
  uint8_t previous = beatpad::velocityFromPeak(0);
  for (uint32_t peak = 1; peak <= 4095; ++peak) {
    const uint8_t velocity = beatpad::velocityFromPeak(
        static_cast<uint16_t>(peak));
    TEST_ASSERT_GREATER_OR_EQUAL_UINT8(previous, velocity);
    previous = velocity;
  }
}

void testScalePeakUnityGainAndAttenuation() {
  TEST_ASSERT_EQUAL_UINT16(1352, beatpad::scalePeak(1352, 256));
  TEST_ASSERT_EQUAL_UINT16(2598, beatpad::scalePeak(1352, 492));
  TEST_ASSERT_EQUAL_UINT16(2596, beatpad::scalePeak(2804, 237));
  TEST_ASSERT_EQUAL_UINT16(0, beatpad::scalePeak(0, 492));
}

void testScalePeakSaturatesAtAdcMax() {
  TEST_ASSERT_EQUAL_UINT16(beatpad::kAdcMax,
                           beatpad::scalePeak(3000, 492));
  TEST_ASSERT_EQUAL_UINT16(beatpad::kAdcMax,
                           beatpad::scalePeak(beatpad::kAdcMax, 492));
}

void testScalePeakEqualizesPadSensitivity() {
  // The medians from the equal-force recording, with the gains in pads.h.
  const uint16_t raw[] = {2570, 1352, 2596, 2416, 2694, 2804, 2485, 2595};
  for (std::size_t i = 0; i < beatpad::kPadCount; ++i) {
    const uint16_t corrected =
        beatpad::scalePeak(raw[i], beatpad::kPads[i].peakGainQ8);
    TEST_ASSERT_LESS_OR_EQUAL_UINT16(2610, corrected);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT16(2590, corrected);
    TEST_ASSERT_EQUAL_UINT8(112, beatpad::velocityFromPeak(corrected));
  }
}

void testHitDetectorFindsSingleTap() {
  beatpad::HitDetector detector;
  beatpad::Hit hit{};
  const uint16_t rows[] = {0, 0, 0, 500, 1200, 800, 300, 100, 0, 0};
  bool emitted = false;
  for (uint32_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i) {
    emitted = pushRow(detector, i * 1000u, rows[i], hit);
    if (emitted) {
      break;
    }
  }
  // The trigger row is t=3000. The window is rows 3000..8000, so the hit is
  // complete when the t=8000 row arrives.
  TEST_ASSERT_TRUE(emitted);
  TEST_ASSERT_EQUAL_UINT64(3000, hit.micros);
  TEST_ASSERT_EQUAL_UINT16(1200, hit.peak);
}

void testHitDetectorIgnoresNoiseAndSlowRamps() {
  beatpad::HitDetector detector;
  beatpad::Hit hit{};
  const uint16_t rows[] = {0, 20, 40, 10, 38, 0, 60, 80, 100, 120, 140};
  for (uint32_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i) {
    TEST_ASSERT_FALSE(pushRow(detector, i * 1000u, rows[i], hit));
  }
  // The last four rows cross the floor but rise by only 20 counts per row.
}

void testHitDetectorDetectsFastTaps() {
  beatpad::HitDetector detector;
  beatpad::Hit hit{};
  bool first = false;
  bool second = false;

  // First tap peaks at 3000 and completes at t=5000.
  for (uint32_t i = 0; i <= 5; ++i) {
    first = pushRow(detector, i * 1000u, i == 0 ? 3000 : 0, hit);
  }
  TEST_ASSERT_TRUE(first);
  TEST_ASSERT_EQUAL_UINT64(0, hit.micros);

  // Stay idle until the 40 ms gate is over, then tap again at 50 ms. This is
  // the 32nd-note-at-150-BPM spacing.
  for (uint32_t t = 6000; t < 50000; t += 1000) {
    TEST_ASSERT_FALSE(pushRow(detector, t, 0, hit));
  }
  for (uint32_t t = 50000; t <= 55000; t += 1000) {
    second = pushRow(detector, t, t == 50000 ? 1200 : 0, hit);
  }
  TEST_ASSERT_TRUE(second);
  TEST_ASSERT_EQUAL_UINT64(50000, hit.micros);
  TEST_ASSERT_EQUAL_UINT16(1200, hit.peak);
}

void testHitDetectorRejectsRingdownShoulder() {
  beatpad::HitDetector detector;
  beatpad::Hit hit{};
  bool emitted = false;

  // A hard tap at t=0, then a tail that never returns to idle before a large
  // secondary movement at t=50 ms. A plain threshold detector would report
  // that movement as a second hit.
  emitted = pushRow(detector, 0, 3000, hit);
  for (uint32_t t = 1000; t <= 5000; t += 1000) {
    emitted = pushRow(detector, t, 0, hit);
  }
  TEST_ASSERT_TRUE(emitted);
  TEST_ASSERT_EQUAL_UINT64(0, hit.micros);

  for (uint32_t t = 6000; t < 50000; t += 1000) {
    // The tail stays above kIdleCeiling, so the detector cannot rearm.
    TEST_ASSERT_FALSE(pushRow(detector, t, 55, hit));
  }
  TEST_ASSERT_FALSE(pushRow(detector, 50000, 800, hit));
  TEST_ASSERT_FALSE(pushRow(detector, 51000, 600, hit));
}

void testHitDetectorRespectsMinimumSpacing() {
  beatpad::HitDetector detector;
  beatpad::Hit hit{};
  bool emitted = false;

  for (uint32_t t = 0; t <= 5000; t += 1000) {
    emitted = pushRow(detector, t, t == 0 ? 3000 : 0, hit);
  }
  TEST_ASSERT_TRUE(emitted);

  // A fresh attack 20 ms after the first hit is too close, even though the
  // signal returned to idle.
  TEST_ASSERT_FALSE(pushRow(detector, 20000, 1200, hit));
  for (uint32_t t = 21000; t <= 30000; t += 1000) {
    TEST_ASSERT_FALSE(pushRow(detector, t, 0, hit));
  }
}

void testHitDetectorRearmsAfterIdleAndSpacing() {
  beatpad::HitDetector detector;
  beatpad::Hit hit{};
  bool emitted = false;

  for (uint32_t t = 0; t <= 5000; t += 1000) {
    emitted = pushRow(detector, t, t == 0 ? 3000 : 0, hit);
  }
  TEST_ASSERT_TRUE(emitted);

  for (uint32_t t = 6000; t < 45000; t += 1000) {
    TEST_ASSERT_FALSE(pushRow(detector, t, 0, hit));
  }
  emitted = pushRow(detector, 45000, 900, hit);
  for (uint32_t t = 46000; t <= 50000; t += 1000) {
    emitted = pushRow(detector, t, 0, hit) || emitted;
  }
  TEST_ASSERT_TRUE(emitted);
  TEST_ASSERT_EQUAL_UINT64(45000, hit.micros);
  TEST_ASSERT_EQUAL_UINT16(900, hit.peak);
}

void testCrosstalkFilterAcceptsIsolatedSoftHit() {
  beatpad::CrosstalkFilter filter;
  TEST_ASSERT_TRUE(filter.accept(2, 1000000, 300));
}

void testCrosstalkFilterRejectsWeakEcho() {
  beatpad::CrosstalkFilter filter;
  TEST_ASSERT_TRUE(filter.accept(0, 1000000, 3000));
  // 10 percent of the source, 3 ms later.
  TEST_ASSERT_FALSE(filter.accept(1, 1003000, 300));
}

void testCrosstalkFilterAcceptsComparableChord() {
  beatpad::CrosstalkFilter filter;
  TEST_ASSERT_TRUE(filter.accept(0, 1000000, 3000));
  TEST_ASSERT_TRUE(filter.accept(1, 1003000, 1200));  // 40 percent
  TEST_ASSERT_TRUE(filter.accept(2, 1006000, 900));   // 30 percent
}

void testCrosstalkFilterAcceptsEqualSoftChord() {
  beatpad::CrosstalkFilter filter;
  TEST_ASSERT_TRUE(filter.accept(0, 1000000, 400));
  TEST_ASSERT_TRUE(filter.accept(1, 1003000, 400));
}

void testCrosstalkFilterAcceptsAtRatioBoundary() {
  beatpad::CrosstalkFilter filter;
  TEST_ASSERT_TRUE(filter.accept(0, 1000000, 3000));
  // 600 is 20 percent of 3000, at the boundary; only smaller peaks are echoes.
  TEST_ASSERT_TRUE(filter.accept(1, 1003000, 600));
}

void testCrosstalkFilterIgnoresOldHits() {
  beatpad::CrosstalkFilter filter;
  TEST_ASSERT_TRUE(filter.accept(0, 1000000, 3000));
  TEST_ASSERT_TRUE(filter.accept(1, 1021000, 300));  // 21 ms later
}

void testCrosstalkFilterUsesStrongestRecentHit() {
  beatpad::CrosstalkFilter filter;
  TEST_ASSERT_TRUE(filter.accept(0, 1000000, 1000));
  TEST_ASSERT_TRUE(filter.accept(1, 1001000, 3000));
  // 500 is half of the 1000 hit but only 16.7 percent of the 3000 hit.
  TEST_ASSERT_FALSE(filter.accept(2, 1002000, 500));
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(testVelocityFloorAndHeadroom);
  RUN_TEST(testVelocityCurveAnchors);
  RUN_TEST(testVelocityCurveKnownPoints);
  RUN_TEST(testVelocityIsMonotonic);
  RUN_TEST(testScalePeakUnityGainAndAttenuation);
  RUN_TEST(testScalePeakSaturatesAtAdcMax);
  RUN_TEST(testScalePeakEqualizesPadSensitivity);
  RUN_TEST(testHitDetectorFindsSingleTap);
  RUN_TEST(testHitDetectorIgnoresNoiseAndSlowRamps);
  RUN_TEST(testHitDetectorDetectsFastTaps);
  RUN_TEST(testHitDetectorRejectsRingdownShoulder);
  RUN_TEST(testHitDetectorRespectsMinimumSpacing);
  RUN_TEST(testHitDetectorRearmsAfterIdleAndSpacing);
  RUN_TEST(testCrosstalkFilterAcceptsIsolatedSoftHit);
  RUN_TEST(testCrosstalkFilterRejectsWeakEcho);
  RUN_TEST(testCrosstalkFilterAcceptsComparableChord);
  RUN_TEST(testCrosstalkFilterAcceptsEqualSoftChord);
  RUN_TEST(testCrosstalkFilterAcceptsAtRatioBoundary);
  RUN_TEST(testCrosstalkFilterIgnoresOldHits);
  RUN_TEST(testCrosstalkFilterUsesStrongestRecentHit);
  return UNITY_END();
}
