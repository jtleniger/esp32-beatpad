// capture.h tests: ring-buffer ordering/capacity and the CSV line formats.
#include <capture.h>
#include <crc.h>
#include <unity.h>

#include <cstdint>
#include <cstring>

namespace {

char line[beatpad::kHeaderCapacity];

void assertLine(const char *expected, std::size_t actual) {
  TEST_ASSERT_EQUAL_UINT32(strlen(expected), actual);
  TEST_ASSERT_EQUAL_STRING(expected, line);
}

}  // namespace

extern "C" void setUp(void) {}
extern "C" void tearDown(void) {}

void testRingIsFifo() {
  beatpad::SampleRing<4> ring;
  TEST_ASSERT_TRUE(ring.empty());
  TEST_ASSERT_EQUAL_UINT32(0, ring.size());
  TEST_ASSERT_TRUE(ring.push({10, 1}));
  TEST_ASSERT_TRUE(ring.push({20, 2}));
  TEST_ASSERT_EQUAL_UINT32(2, ring.size());

  beatpad::Sample sample{};
  TEST_ASSERT_TRUE(ring.pop(sample));
  TEST_ASSERT_EQUAL_UINT64(10, sample.micros);
  TEST_ASSERT_EQUAL_UINT16(1, sample.raw);
  TEST_ASSERT_TRUE(ring.pop(sample));
  TEST_ASSERT_EQUAL_UINT64(20, sample.micros);
  TEST_ASSERT_EQUAL_UINT16(2, sample.raw);
  TEST_ASSERT_FALSE(ring.pop(sample));
  TEST_ASSERT_TRUE(ring.empty());
}

void testRingKeepsOneSlotFree() {
  beatpad::SampleRing<4> ring;
  TEST_ASSERT_TRUE(ring.push({1, 1}));
  TEST_ASSERT_TRUE(ring.push({2, 2}));
  TEST_ASSERT_TRUE(ring.push({3, 3}));
  TEST_ASSERT_TRUE(ring.full());
  TEST_ASSERT_EQUAL_UINT32(3, ring.size());
  // Full means "no room for another sample", not "wrapped".
  TEST_ASSERT_FALSE(ring.push({4, 4}));
  TEST_ASSERT_EQUAL_UINT32(3, ring.size());
}

void testRingWrapsWithoutReordering() {
  beatpad::SampleRing<4> ring;
  beatpad::Sample sample{};

  // Push/pop across several wraps of the head and tail indices.
  for (uint64_t round = 0; round < 10; ++round) {
    for (uint64_t i = 0; i < 3; ++i) {
      TEST_ASSERT_TRUE(ring.push({round * 100 + i, static_cast<uint16_t>(i)}));
    }
    for (uint64_t i = 0; i < 3; ++i) {
      TEST_ASSERT_TRUE(ring.pop(sample));
      TEST_ASSERT_EQUAL_UINT64(round * 100 + i, sample.micros);
      TEST_ASSERT_EQUAL_UINT16(i, sample.raw);
    }
    TEST_ASSERT_TRUE(ring.empty());
  }
}

void testFullRingDropsOnlyTheNewest() {
  beatpad::SampleRing<2> ring;
  TEST_ASSERT_TRUE(ring.push({1, 1}));
  TEST_ASSERT_FALSE(ring.push({2, 2}));
  beatpad::Sample sample{};
  TEST_ASSERT_TRUE(ring.pop(sample));
  TEST_ASSERT_EQUAL_UINT64(1, sample.micros);
  TEST_ASSERT_FALSE(ring.pop(sample));
}

void testCrc8KnownVector() {
  // CRC-8/ATM check value for the standard "123456789" message.
  TEST_ASSERT_EQUAL_UINT8(0xF4, beatpad::crc8("123456789", 9));
  TEST_ASSERT_EQUAL_UINT8(0x23, beatpad::crc8("0,0", 3));
}

void testPeakRowKeepsBucketMaximum() {
  beatpad::PeakRowBuilder builder(1000);
  beatpad::Sample row{};
  TEST_ASSERT_FALSE(builder.push({0, 100}, row));
  TEST_ASSERT_FALSE(builder.push({250, 900}, row));
  TEST_ASSERT_FALSE(builder.push({500, 400}, row));
  TEST_ASSERT_FALSE(builder.push({750, 700}, row));
  TEST_ASSERT_TRUE(builder.push({1000, 50}, row));
  TEST_ASSERT_EQUAL_UINT64(0, row.micros);
  TEST_ASSERT_EQUAL_UINT16(900, row.raw);
  TEST_ASSERT_TRUE(builder.pending());
}

void testPeakRowFloorsBucketStart() {
  beatpad::PeakRowBuilder builder(1000);
  beatpad::Sample row{};
  TEST_ASSERT_FALSE(builder.push({1999, 777}, row));
  TEST_ASSERT_TRUE(builder.push({2000, 888}, row));
  TEST_ASSERT_EQUAL_UINT64(1000, row.micros);
  TEST_ASSERT_EQUAL_UINT16(777, row.raw);
}

void testPeakRowSkipsEmptyBuckets() {
  beatpad::PeakRowBuilder builder(1000);
  beatpad::Sample row{};
  TEST_ASSERT_FALSE(builder.push({0, 10}, row));
  // Buckets 1000..4000 received no samples; the next row must not pretend
  // those milliseconds were captured.
  TEST_ASSERT_TRUE(builder.push({5000, 20}, row));
  TEST_ASSERT_EQUAL_UINT64(0, row.micros);
  TEST_ASSERT_EQUAL_UINT16(10, row.raw);
  TEST_ASSERT_TRUE(builder.push({6000, 30}, row));
  TEST_ASSERT_EQUAL_UINT64(5000, row.micros);
  TEST_ASSERT_EQUAL_UINT16(20, row.raw);
}

void testFormatSampleLineSmallest() {
  const std::size_t length =
      beatpad::formatSampleLine(line, sizeof(line), beatpad::Sample{0, 0});
  assertLine("0,0,23\n", length);
}

void testFormatSampleLineTypical() {
  const std::size_t length = beatpad::formatSampleLine(
      line, sizeof(line), beatpad::Sample{1234567, 2048});
  assertLine("1234567,2048,14\n", length);
}

void testFormatSampleLineExtremes() {
  // uint64 max timestamp and 12-bit full scale: the longest row this firmware
  // can emit must fit kSampleLineCapacity.
  const std::size_t length = beatpad::formatSampleLine(
      line, sizeof(line), beatpad::Sample{UINT64_MAX, 4095});
  TEST_ASSERT_EQUAL_STRING("18446744073709551615,4095,0E\n", line);
  TEST_ASSERT_LESS_OR_EQUAL_UINT32(beatpad::kSampleLineCapacity, length + 1);
  TEST_ASSERT_EQUAL_UINT32(strlen(line), length);
}

void testFormatSampleLineRejectsTinyBuffer() {
  char tiny[6];
  memset(tiny, 'x', sizeof(tiny));
  TEST_ASSERT_EQUAL_UINT32(
      0, beatpad::formatSampleLine(tiny, sizeof(tiny), beatpad::Sample{12, 34}));
  TEST_ASSERT_EQUAL_STRING("", tiny);
}

void testFormatSampleLineExactFitNeedsNul() {
  // "12,34,42\n" is 9 bytes; 10 bytes is the smallest buffer that holds it plus
  // NUL.
  char exact[10];
  TEST_ASSERT_EQUAL_UINT32(
      9, beatpad::formatSampleLine(exact, sizeof(exact), beatpad::Sample{12, 34}));
  TEST_ASSERT_EQUAL_STRING("12,34,42\n", exact);

  char tight[9];
  TEST_ASSERT_EQUAL_UINT32(0, beatpad::formatSampleLine(
                                  tight, sizeof(tight), beatpad::Sample{12, 34}));
  TEST_ASSERT_EQUAL_STRING("", tight);
}

void testFormatOverrunLine() {
  const std::size_t length =
      beatpad::formatOverrunLine(line, sizeof(line), 4294967295U,
                                 UINT64_MAX);
  assertLine("# overrun,total=4294967295,time_us=18446744073709551615\n",
             length);
  TEST_ASSERT_LESS_OR_EQUAL_UINT32(beatpad::kEventLineCapacity, length + 1);
}

void testFormatOverrunLineRejectsTinyBuffer() {
  char tiny[16];
  TEST_ASSERT_EQUAL_UINT32(0, beatpad::formatOverrunLine(tiny, sizeof(tiny), 1,
                                                         2));
  TEST_ASSERT_EQUAL_STRING("", tiny);
}

void testFormatMissedLine() {
  const std::size_t length = beatpad::formatMissedLine(
      line, sizeof(line), 4294967295U, UINT64_MAX);
  assertLine("# missed,total=4294967295,time_us=18446744073709551615\n",
             length);
  TEST_ASSERT_LESS_OR_EQUAL_UINT32(beatpad::kEventLineCapacity, length + 1);
}

void testFormatMissedLineRejectsTinyBuffer() {
  char tiny[16];
  TEST_ASSERT_EQUAL_UINT32(
      0, beatpad::formatMissedLine(tiny, sizeof(tiny), 1, 2));
  TEST_ASSERT_EQUAL_STRING("", tiny);
}

void testFormatCaptureHeader() {
  const std::size_t length = beatpad::formatCaptureHeader(
      line, sizeof(line), 34, 6, 4000, 1000);
  const char *expected =
      "# beatpad peak-hold ADC capture v2\n"
      "# pin=34,adc_channel=6,rate_hz=4000,row_hz=1000,resolution=12\n"
      "# columns=time_us,raw,crc8\n";
  assertLine(expected, length);
  TEST_ASSERT_LESS_OR_EQUAL_UINT32(beatpad::kHeaderCapacity, length + 1);
}

void testFormatCaptureHeaderRejectsTinyBuffer() {
  char tiny[32];
  TEST_ASSERT_EQUAL_UINT32(
      0, beatpad::formatCaptureHeader(tiny, sizeof(tiny), 34, 6, 4000, 1000));
  TEST_ASSERT_EQUAL_STRING("", tiny);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(testRingIsFifo);
  RUN_TEST(testRingKeepsOneSlotFree);
  RUN_TEST(testRingWrapsWithoutReordering);
  RUN_TEST(testFullRingDropsOnlyTheNewest);
  RUN_TEST(testCrc8KnownVector);
  RUN_TEST(testPeakRowKeepsBucketMaximum);
  RUN_TEST(testPeakRowFloorsBucketStart);
  RUN_TEST(testPeakRowSkipsEmptyBuckets);
  RUN_TEST(testFormatSampleLineSmallest);
  RUN_TEST(testFormatSampleLineTypical);
  RUN_TEST(testFormatSampleLineExtremes);
  RUN_TEST(testFormatSampleLineRejectsTinyBuffer);
  RUN_TEST(testFormatSampleLineExactFitNeedsNul);
  RUN_TEST(testFormatOverrunLine);
  RUN_TEST(testFormatOverrunLineRejectsTinyBuffer);
  RUN_TEST(testFormatMissedLine);
  RUN_TEST(testFormatMissedLineRejectsTinyBuffer);
  RUN_TEST(testFormatCaptureHeader);
  RUN_TEST(testFormatCaptureHeaderRejectsTinyBuffer);
  return UNITY_END();
}
