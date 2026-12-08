// protocol.h tests: MIDI frame bytes, log frames, checksums, buffer limits, and
// the default GM drum-note pad map.
#include <crc.h>
#include <pads.h>
#include <protocol.h>
#include <unity.h>

#include <cstdint>
#include <cstring>

namespace {

char frame[beatpad::kSerialMaxFrameSize];

void assertBytes(const uint8_t *expected, std::size_t length,
                 std::size_t actual) {
  TEST_ASSERT_EQUAL_UINT32(length, actual);
  TEST_ASSERT_EQUAL_MEMORY(expected, frame, length);
}

// Recomputes the checksum from the frame bytes so each test also proves that
// the checksum covers exactly version, type, length, and payload.
void assertValidFrame(std::size_t length, uint8_t type,
                      const uint8_t *payload, std::size_t payloadLength) {
  const uint8_t *bytes = reinterpret_cast<const uint8_t *>(frame);
  TEST_ASSERT_GREATER_OR_EQUAL_UINT32(beatpad::kSerialHeaderSize + 1, length);
  TEST_ASSERT_EQUAL_UINT8(beatpad::kSerialSync0, bytes[0]);
  TEST_ASSERT_EQUAL_UINT8(beatpad::kSerialSync1, bytes[1]);
  TEST_ASSERT_EQUAL_UINT8(beatpad::kSerialProtocolVersion, bytes[2]);
  TEST_ASSERT_EQUAL_UINT8(type, bytes[3]);
  TEST_ASSERT_EQUAL_UINT32(payloadLength, bytes[4]);
  TEST_ASSERT_EQUAL_UINT32(beatpad::kSerialHeaderSize + payloadLength + 1,
                           length);
  TEST_ASSERT_EQUAL_MEMORY(payload, bytes + beatpad::kSerialHeaderSize,
                           payloadLength);
  TEST_ASSERT_EQUAL_UINT8(
      beatpad::crc8(frame + 2, beatpad::kSerialHeaderSize - 2 + payloadLength),
      bytes[beatpad::kSerialHeaderSize + payloadLength]);
}

}  // namespace

extern "C" void setUp(void) {}
extern "C" void tearDown(void) {}

void testFormatNoteOnFrame() {
  const std::size_t length = beatpad::formatMidiNoteOnFrame(
      frame, sizeof(frame), 10, 36, 96);
  const uint8_t expected[] = {0xA5, 0x5A, 0x01, 0x01, 0x03,
                              0x99, 0x24, 0x60, 0x3F};
  assertBytes(expected, sizeof(expected), length);
}

void testFormatNoteOffFrame() {
  const std::size_t length = beatpad::formatMidiNoteOffFrame(
      frame, sizeof(frame), 10, 36);
  const uint8_t expected[] = {0xA5, 0x5A, 0x01, 0x01, 0x03,
                              0x89, 0x24, 0x00, 0xBA};
  assertBytes(expected, sizeof(expected), length);
}

void testFormatNoteFramesAtChannelAndDataLimits() {
  std::size_t length =
      beatpad::formatMidiNoteOnFrame(frame, sizeof(frame), 1, 127, 127);
  TEST_ASSERT_EQUAL_UINT8(0x90, static_cast<uint8_t>(frame[5]));
  TEST_ASSERT_EQUAL_UINT8(127, static_cast<uint8_t>(frame[6]));
  TEST_ASSERT_EQUAL_UINT8(127, static_cast<uint8_t>(frame[7]));
  TEST_ASSERT_EQUAL_UINT32(beatpad::kMidiFrameCapacity, length);

  length = beatpad::formatMidiNoteOffFrame(frame, sizeof(frame), 16, 81);
  const uint8_t payload[] = {0x8F, 81, 0};
  assertValidFrame(length, beatpad::kSerialFrameMidi, payload,
                   sizeof(payload));
}

void testFormatNoteFramesRejectBadFields() {
  char tiny[beatpad::kMidiFrameCapacity];
  TEST_ASSERT_EQUAL_UINT32(
      0, beatpad::formatMidiNoteOnFrame(tiny, sizeof(tiny), 0, 36, 96));
  TEST_ASSERT_EQUAL_STRING("", tiny);
  TEST_ASSERT_EQUAL_UINT32(
      0, beatpad::formatMidiNoteOnFrame(tiny, sizeof(tiny), 17, 36, 96));
  TEST_ASSERT_EQUAL_UINT32(
      0, beatpad::formatMidiNoteOnFrame(tiny, sizeof(tiny), 10, 128, 96));
  TEST_ASSERT_EQUAL_UINT32(
      0, beatpad::formatMidiNoteOnFrame(tiny, sizeof(tiny), 10, 36, 128));
  TEST_ASSERT_EQUAL_UINT32(
      0, beatpad::formatMidiNoteOffFrame(tiny, sizeof(tiny), 10, 128));
}

void testFormatRejectsTinyBuffer() {
  char tiny[beatpad::kMidiFrameCapacity - 1];
  memset(tiny, 'x', sizeof(tiny));
  TEST_ASSERT_EQUAL_UINT32(
      0, beatpad::formatMidiNoteOnFrame(tiny, sizeof(tiny), 10, 36, 96));
  TEST_ASSERT_EQUAL_STRING("", tiny);
}

void testFormatLogFrame() {
  const std::size_t length =
      beatpad::formatLogFrame(frame, sizeof(frame), "beatpad serial v1");
  const char *text = "beatpad serial v1";
  assertValidFrame(length, beatpad::kSerialFrameLog,
                   reinterpret_cast<const uint8_t *>(text), strlen(text));
  TEST_ASSERT_EQUAL_UINT32(23, length);
}

void testFormatLogFrameAtPayloadLimit() {
  char text[beatpad::kSerialMaxPayload + 2];
  memset(text, 'x', beatpad::kSerialMaxPayload);
  text[beatpad::kSerialMaxPayload] = '\0';
  text[beatpad::kSerialMaxPayload + 1] = '\0';

  const std::size_t length =
      beatpad::formatLogFrame(frame, sizeof(frame), text);
  TEST_ASSERT_EQUAL_UINT32(beatpad::kSerialMaxFrameSize, length);
  assertValidFrame(length, beatpad::kSerialFrameLog,
                   reinterpret_cast<const uint8_t *>(text),
                   beatpad::kSerialMaxPayload);

  text[beatpad::kSerialMaxPayload] = 'x';
  text[beatpad::kSerialMaxPayload + 1] = '\0';
  TEST_ASSERT_EQUAL_UINT32(
      0, beatpad::formatLogFrame(frame, sizeof(frame), text));
  TEST_ASSERT_EQUAL_STRING("", frame);
}

void testFormatOverrunFrame() {
  const std::size_t length = beatpad::formatOverrunFrame(
      frame, sizeof(frame), 4294967295U, UINT64_MAX);
  const char *text =
      "overrun total=4294967295 time_us=18446744073709551615";
  assertValidFrame(length, beatpad::kSerialFrameLog,
                   reinterpret_cast<const uint8_t *>(text), strlen(text));
  TEST_ASSERT_EQUAL_UINT32(59, length);
}

void testFormatMissedFrame() {
  const std::size_t length = beatpad::formatMissedFrame(
      frame, sizeof(frame), 4294967295U, UINT64_MAX);
  const char *text =
      "missed total=4294967295 time_us=18446744073709551615";
  assertValidFrame(length, beatpad::kSerialFrameLog,
                   reinterpret_cast<const uint8_t *>(text), strlen(text));
  TEST_ASSERT_EQUAL_UINT32(58, length);
}

void testDefaultPadMapUsesDistinctGmDrumNotes() {
  TEST_ASSERT_EQUAL_UINT8(10, beatpad::kMidiChannel);
  for (std::size_t i = 0; i < beatpad::kPadCount; ++i) {
    const uint8_t note = beatpad::kPads[i].midiNote;
    TEST_ASSERT_GREATER_OR_EQUAL_UINT8(35, note);
    TEST_ASSERT_LESS_OR_EQUAL_UINT8(81, note);
    for (std::size_t j = 0; j < i; ++j) {
      TEST_ASSERT_NOT_EQUAL_UINT8(beatpad::kPads[j].midiNote, note);
    }
  }
  TEST_ASSERT_EQUAL_UINT8(36, beatpad::kPads[0].midiNote);
  TEST_ASSERT_EQUAL_UINT8(38, beatpad::kPads[1].midiNote);
}

int main(void) {
  UNITY_BEGIN();
  RUN_TEST(testFormatNoteOnFrame);
  RUN_TEST(testFormatNoteOffFrame);
  RUN_TEST(testFormatNoteFramesAtChannelAndDataLimits);
  RUN_TEST(testFormatNoteFramesRejectBadFields);
  RUN_TEST(testFormatRejectsTinyBuffer);
  RUN_TEST(testFormatLogFrame);
  RUN_TEST(testFormatLogFrameAtPayloadLimit);
  RUN_TEST(testFormatOverrunFrame);
  RUN_TEST(testFormatMissedFrame);
  RUN_TEST(testDefaultPadMapUsesDistinctGmDrumNotes);
  return UNITY_END();
}
