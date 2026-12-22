// Tests for FrameDecoder (M0 task 2). They start disabled because the decoder is a stub.
// Remove the DISABLED_ prefix from one test, watch it fail, make it pass, repeat.
// Then add your own: what should happen if 0x0B shows up in the middle of a frame?

#include "hl7engine/mllp.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

const std::string kMsg =
    "MSH|^~\\&|REGSYS|HOSP|EHR|HOSP|20261220103000||ADT^A01^ADT_A01|MSG00001|P|2.5.1\r"
    "PID|1||123456^^^HOSP^MR||DOE^JANE\r";

}  // namespace

TEST(FrameDecoder, DISABLED_DecodesOneCompleteFrame) {
  hl7::FrameDecoder decoder;
  const auto result = decoder.feed(hl7::frame(kMsg));
  ASSERT_EQ(result.frames.size(), 1U);
  EXPECT_EQ(result.frames[0], kMsg);
  EXPECT_TRUE(result.errors.empty());
}

TEST(FrameDecoder, DISABLED_HandlesOneBytePerRead) {
  hl7::FrameDecoder decoder;
  std::vector<std::string> frames;
  for (const char c : hl7::frame(kMsg)) {
    auto result = decoder.feed(std::string_view(&c, 1));
    frames.insert(frames.end(), result.frames.begin(), result.frames.end());
  }
  ASSERT_EQ(frames.size(), 1U);
  EXPECT_EQ(frames[0], kMsg);
}

TEST(FrameDecoder, DISABLED_DecodesThreeFramesInOneRead) {
  hl7::FrameDecoder decoder;
  const auto result = decoder.feed(hl7::frame(kMsg) + hl7::frame(kMsg) + hl7::frame(kMsg));
  EXPECT_EQ(result.frames.size(), 3U);
}

TEST(FrameDecoder, DISABLED_SkipsJunkBeforeStartByte) {
  hl7::FrameDecoder decoder;
  const auto result = decoder.feed("garbage" + hl7::frame(kMsg));
  ASSERT_EQ(result.frames.size(), 1U);
  EXPECT_EQ(result.frames[0], kMsg);
  ASSERT_EQ(result.errors.size(), 1U);
  EXPECT_EQ(result.errors[0], hl7::FrameError::JunkBeforeStart);
}

TEST(FrameDecoder, DISABLED_RejectsOversizedFrameThenRecovers) {
  hl7::FrameDecoder decoder(16);
  const auto result = decoder.feed(hl7::frame(std::string(17, 'A')) +  // one byte over
                                   hl7::frame(std::string(16, 'B')));  // exactly at limit
  ASSERT_EQ(result.frames.size(), 1U);
  EXPECT_EQ(result.frames[0], std::string(16, 'B'));
  ASSERT_EQ(result.errors.size(), 1U);  // the rest of the big frame is NOT reported as junk
  EXPECT_EQ(result.errors[0], hl7::FrameError::FrameTooLarge);
}

TEST(FrameDecoder, DISABLED_DropsFrameWithBadTerminator) {
  hl7::FrameDecoder decoder;
  const auto result = decoder.feed(std::string("\x0B"
                                               "MSH|bad"
                                               "\x1C"
                                               "X") +
                                   hl7::frame(kMsg));
  ASSERT_EQ(result.frames.size(), 1U);
  EXPECT_EQ(result.frames[0], kMsg);
  ASSERT_EQ(result.errors.size(), 1U);
  EXPECT_EQ(result.errors[0], hl7::FrameError::BadTerminator);
}
