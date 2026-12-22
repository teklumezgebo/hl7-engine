// Tests for FrameDecoder and frame() (issue #2, M0 task 2). State table: design doc section 6.2.
// Every test builds its own decoder, so they are independent and can run in any order.
// To work through them one at a time while implementing:
//   ctest --preset dev -R FrameDecoder.DecodesOneCompleteFrame
// MLLP bytes: 0x0B starts a frame, 0x1C 0x0D ends it. Watch out for \x in literals:
// it eats every hex digit after it, so "\x1C" "C" must stay split.

#include "hl7engine/mllp.hpp"

#include <gtest/gtest.h>

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

using hl7::FrameError;

namespace {

const std::string kMsg =
    "MSH|^~\\&|REGSYS|HOSP|EHR|HOSP|20261220103000||ADT^A01^ADT_A01|MSG00001|P|2.5.1\r"
    "PID|1||123456^^^HOSP^MR||DOE^JANE\r";

constexpr char kVT = '\x0B';
constexpr char kFS = '\x1C';
constexpr char kCR = '\x0D';

// Feeds each chunk in order and merges the results, the way the server loop will.
hl7::FeedResult feed_all(hl7::FrameDecoder& decoder,
                         std::initializer_list<std::string_view> chunks) {
  hl7::FeedResult all;
  for (const auto chunk : chunks) {
    auto r = decoder.feed(chunk);
    all.frames.insert(all.frames.end(), r.frames.begin(), r.frames.end());
    all.errors.insert(all.errors.end(), r.errors.begin(), r.errors.end());
  }
  return all;
}

}  // namespace

// ---------- frame() ----------

TEST(Frame, WrapsMessageInMllpMarkers) {
  const std::string framed = hl7::frame("ABC");
  EXPECT_EQ(framed, std::string{kVT} + "ABC" + kFS + kCR);
}

TEST(Frame, EmptyMessageIsJustMarkers) { EXPECT_EQ(hl7::frame(""), (std::string{kVT, kFS, kCR})); }

// ---------- happy path ----------

TEST(FrameDecoder, DecodesOneCompleteFrame) {
  hl7::FrameDecoder decoder;
  const auto result = decoder.feed(hl7::frame(kMsg));
  ASSERT_EQ(result.frames.size(), 1U);
  EXPECT_EQ(result.frames[0], kMsg);
  EXPECT_TRUE(result.errors.empty());
}

TEST(FrameDecoder, CarriageReturnInsideMessageDoesNotEndFrame) {
  hl7::FrameDecoder decoder;
  const std::string msg = "MSH|a\rPID|b\rPV1|c\r";
  const auto result = decoder.feed(hl7::frame(msg));
  ASSERT_EQ(result.frames.size(), 1U);
  EXPECT_EQ(result.frames[0], msg);
}

TEST(FrameDecoder, DecodesThreeFramesInOneReadInOrder) {
  hl7::FrameDecoder decoder;
  const auto result = decoder.feed(hl7::frame("ONE") + hl7::frame("TWO") + hl7::frame("THREE"));
  EXPECT_EQ(result.frames, (std::vector<std::string>{"ONE", "TWO", "THREE"}));
  EXPECT_TRUE(result.errors.empty());
}

TEST(FrameDecoder, DecoderIsReusableAfterAFrame) {
  hl7::FrameDecoder decoder;
  ASSERT_EQ(decoder.feed(hl7::frame("ONE")).frames.size(), 1U);
  const auto second = decoder.feed(hl7::frame("TWO"));
  EXPECT_EQ(second.frames, (std::vector<std::string>{"TWO"}));
  EXPECT_TRUE(second.errors.empty());
}

// ---------- split reads: state must survive between feed() calls ----------

TEST(FrameDecoder, HandlesOneBytePerRead) {
  hl7::FrameDecoder decoder;
  std::vector<std::string> frames;
  for (const char c : hl7::frame(kMsg)) {
    auto result = decoder.feed(std::string_view(&c, 1));
    EXPECT_TRUE(result.errors.empty());
    frames.insert(frames.end(), result.frames.begin(), result.frames.end());
  }
  ASSERT_EQ(frames.size(), 1U);
  EXPECT_EQ(frames[0], kMsg);
}

TEST(FrameDecoder, SplitAtEveryPositionDecodesTheSame) {
  const std::string framed = hl7::frame(kMsg);
  for (std::size_t cut = 1; cut < framed.size(); ++cut) {
    SCOPED_TRACE("cut at byte " + std::to_string(cut));
    hl7::FrameDecoder decoder;
    const std::string_view all = framed;
    const auto result = feed_all(decoder, {all.substr(0, cut), all.substr(cut)});
    ASSERT_EQ(result.frames.size(), 1U);
    EXPECT_EQ(result.frames[0], kMsg);
    EXPECT_TRUE(result.errors.empty());
  }
}

TEST(FrameDecoder, SplitBetweenEndBytes) {
  hl7::FrameDecoder decoder;
  const auto first = decoder.feed(std::string{kVT} + "ABC" + kFS);
  EXPECT_TRUE(first.frames.empty());  // not finished until 0x0D arrives
  EXPECT_TRUE(first.errors.empty());
  const auto second = decoder.feed(std::string{kCR});
  EXPECT_EQ(second.frames, (std::vector<std::string>{"ABC"}));
  EXPECT_TRUE(second.errors.empty());
}

TEST(FrameDecoder, PartialFrameEmitsNothing) {
  hl7::FrameDecoder decoder;
  const auto result = decoder.feed(std::string{kVT} + "MSH|half a message");
  EXPECT_TRUE(result.frames.empty());
  EXPECT_TRUE(result.errors.empty());
}

TEST(FrameDecoder, FrameSpanningManyChunksWithOthersAround) {
  hl7::FrameDecoder decoder;
  const std::string a = hl7::frame("A");
  const std::string b = hl7::frame("BBBB");
  const std::string c = hl7::frame("C");
  // "A" complete + start of "BBBB" | middle of "BBBB" | end of "BBBB" + "C" complete
  const std::string s1 = a + b.substr(0, 2);
  const std::string s2 = b.substr(2, 2);
  const std::string s3 = b.substr(4) + c;
  const auto result = feed_all(decoder, {s1, s2, s3});
  EXPECT_EQ(result.frames, (std::vector<std::string>{"A", "BBBB", "C"}));
  EXPECT_TRUE(result.errors.empty());
}

// ---------- empty input / empty frame ----------

TEST(FrameDecoder, EmptyInputDoesNothing) {
  hl7::FrameDecoder decoder;
  const auto result = decoder.feed("");
  EXPECT_TRUE(result.frames.empty());
  EXPECT_TRUE(result.errors.empty());
}

// Decided in design doc 6.2: emit "" and let parse_msh reject it, so the sender gets AR.
TEST(FrameDecoder, EmptyFrameIsEmittedAsEmptyString) {
  hl7::FrameDecoder decoder;
  const auto result = decoder.feed(hl7::frame(""));
  EXPECT_EQ(result.frames, (std::vector<std::string>{""}));
  EXPECT_TRUE(result.errors.empty());
}

// ---------- junk ----------

TEST(FrameDecoder, SkipsJunkBeforeStartByte) {
  hl7::FrameDecoder decoder;
  const auto result = decoder.feed("garbage" + hl7::frame(kMsg));
  ASSERT_EQ(result.frames.size(), 1U);
  EXPECT_EQ(result.frames[0], kMsg);
  EXPECT_EQ(result.errors, (std::vector<FrameError>{FrameError::JunkBeforeStart}));
}

TEST(FrameDecoder, JunkRunSplitAcrossReadsIsReportedOnce) {
  hl7::FrameDecoder decoder;
  const std::string tail = "bage" + hl7::frame("A");
  const auto result = feed_all(decoder, {"gar", tail});
  EXPECT_EQ(result.frames, (std::vector<std::string>{"A"}));
  EXPECT_EQ(result.errors, (std::vector<FrameError>{FrameError::JunkBeforeStart}));
}

TEST(FrameDecoder, TwoSeparateJunkRunsAreReportedTwice) {
  hl7::FrameDecoder decoder;
  const auto result = decoder.feed("junk1" + hl7::frame("A") + "junk2" + hl7::frame("B"));
  EXPECT_EQ(result.frames, (std::vector<std::string>{"A", "B"}));
  EXPECT_EQ(result.errors,
            (std::vector<FrameError>{FrameError::JunkBeforeStart, FrameError::JunkBeforeStart}));
}

TEST(FrameDecoder, StrayEndBytesOutsideFrameAreJunk) {
  hl7::FrameDecoder decoder;
  const auto result = decoder.feed(std::string{kFS, kCR} + hl7::frame("A"));
  EXPECT_EQ(result.frames, (std::vector<std::string>{"A"}));
  EXPECT_EQ(result.errors, (std::vector<FrameError>{FrameError::JunkBeforeStart}));
}

TEST(FrameDecoder, OnlyJunkEmitsNoFrames) {
  hl7::FrameDecoder decoder;
  const auto result = decoder.feed("no frame here\r\n");
  EXPECT_TRUE(result.frames.empty());
  EXPECT_EQ(result.errors, (std::vector<FrameError>{FrameError::JunkBeforeStart}));
}

// ---------- size limit ----------

TEST(FrameDecoder, RejectsOversizedFrameThenRecovers) {
  hl7::FrameDecoder decoder(16);
  const auto result = decoder.feed(hl7::frame(std::string(17, 'A')) +  // one byte over
                                   hl7::frame(std::string(16, 'B')));  // exactly at limit
  EXPECT_EQ(result.frames, (std::vector<std::string>{std::string(16, 'B')}));
  // The rest of the big frame (including its 0x1C 0x0D) is NOT reported as junk.
  EXPECT_EQ(result.errors, (std::vector<FrameError>{FrameError::FrameTooLarge}));
}

TEST(FrameDecoder, OversizedFrameReportedOnceNoMatterHowBig) {
  hl7::FrameDecoder decoder(16);
  const auto result = decoder.feed(hl7::frame(std::string(10'000, 'A')));
  EXPECT_TRUE(result.frames.empty());
  EXPECT_EQ(result.errors, (std::vector<FrameError>{FrameError::FrameTooLarge}));
}

// The limit counts bytes across reads, not per chunk.
TEST(FrameDecoder, OversizedFrameSplitAcrossReads) {
  hl7::FrameDecoder decoder(16);
  const std::string start = std::string{kVT} + std::string(10, 'A');
  const std::string rest = std::string(7, 'A') + kFS + kCR;
  const std::string next = hl7::frame("OK");
  const auto result = feed_all(decoder, {start, rest, next});
  EXPECT_EQ(result.frames, (std::vector<std::string>{"OK"}));
  EXPECT_EQ(result.errors, (std::vector<FrameError>{FrameError::FrameTooLarge}));
}

TEST(FrameDecoder, DefaultLimitIsOneMebibyte) {
  hl7::FrameDecoder decoder;
  const std::string at_limit(hl7::kDefaultMaxFrameBytes, 'A');
  const std::string over_limit(hl7::kDefaultMaxFrameBytes + 1, 'B');
  const auto result = decoder.feed(hl7::frame(at_limit) + hl7::frame(over_limit));
  ASSERT_EQ(result.frames.size(), 1U);
  EXPECT_EQ(result.frames[0].size(), hl7::kDefaultMaxFrameBytes);
  EXPECT_EQ(result.errors, (std::vector<FrameError>{FrameError::FrameTooLarge}));
}

// ---------- bad terminator ----------

TEST(FrameDecoder, DropsFrameWithBadTerminator) {
  hl7::FrameDecoder decoder;
  const auto result = decoder.feed(std::string("\x0B"
                                               "MSH|bad"
                                               "\x1C"
                                               "X") +
                                   hl7::frame(kMsg));
  ASSERT_EQ(result.frames.size(), 1U);
  EXPECT_EQ(result.frames[0], kMsg);
  EXPECT_EQ(result.errors, (std::vector<FrameError>{FrameError::BadTerminator}));
}

// Decided in design doc 6.2: a 0x0B right after 0x1C still starts the next frame,
// so one bad frame doesn't also swallow the good one behind it.
TEST(FrameDecoder, BadTerminatorFollowedDirectlyByStartByte) {
  hl7::FrameDecoder decoder;
  const auto result = decoder.feed(std::string{kVT} + "bad" + kFS + hl7::frame("GOOD"));
  EXPECT_EQ(result.frames, (std::vector<std::string>{"GOOD"}));
  EXPECT_EQ(result.errors, (std::vector<FrameError>{FrameError::BadTerminator}));
}

TEST(FrameDecoder, BadTerminatorSplitAcrossReads) {
  hl7::FrameDecoder decoder;
  const std::string first = std::string{kVT} + "bad" + kFS;
  const std::string second = "X" + hl7::frame("GOOD");
  const auto result = feed_all(decoder, {first, second});
  EXPECT_EQ(result.frames, (std::vector<std::string>{"GOOD"}));
  EXPECT_EQ(result.errors, (std::vector<FrameError>{FrameError::BadTerminator}));
}

// ---------- start byte inside a frame (design doc 6.2, open question 3) ----------

TEST(FrameDecoder, StartByteInsideFrameDropsPartialAndStartsFresh) {
  hl7::FrameDecoder decoder;
  const auto result = decoder.feed(std::string{kVT} + "MSH|cut off" + hl7::frame("WHOLE"));
  EXPECT_EQ(result.frames, (std::vector<std::string>{"WHOLE"}));
  EXPECT_EQ(result.errors, (std::vector<FrameError>{FrameError::StartInsideFrame}));
}

TEST(FrameDecoder, StartByteInsideFrameAcrossReads) {
  hl7::FrameDecoder decoder;
  const std::string first = std::string{kVT} + "MSH|cut off";
  const std::string second = hl7::frame("WHOLE");
  const auto result = feed_all(decoder, {first, second});
  EXPECT_EQ(result.frames, (std::vector<std::string>{"WHOLE"}));
  EXPECT_EQ(result.errors, (std::vector<FrameError>{FrameError::StartInsideFrame}));
}

// The new frame's size count starts from zero, not from the dropped partial.
TEST(FrameDecoder, StartByteInsideFrameResetsSizeCount) {
  hl7::FrameDecoder decoder(16);
  const auto result =
      decoder.feed(std::string{kVT} + std::string(10, 'A') + hl7::frame(std::string(16, 'B')));
  EXPECT_EQ(result.frames, (std::vector<std::string>{std::string(16, 'B')}));
  EXPECT_EQ(result.errors, (std::vector<FrameError>{FrameError::StartInsideFrame}));
}

// ---------- byte safety ----------

// Every byte value except the two MLLP markers must pass through unchanged
// (MLLP has no escaping, so 0x0B and 0x1C can never be inside a message).
TEST(FrameDecoder, RoundTripsEveryNonMarkerByte) {
  std::string msg;
  for (int b = 0; b < 256; ++b) {
    const char c = static_cast<char>(b);
    if (c != kVT && c != kFS) {
      msg += c;
    }
  }
  ASSERT_EQ(msg.size(), 254U);  // includes \0, \r, and high bytes 0x80-0xFF
  hl7::FrameDecoder decoder;
  const auto result = decoder.feed(hl7::frame(msg));
  ASSERT_EQ(result.frames.size(), 1U);
  EXPECT_EQ(result.frames[0], msg);
  EXPECT_TRUE(result.errors.empty());
}

// Frames are owned copies: they must stay valid after the input buffer is overwritten.
// (If the decoder returned string_views into the input, ASan would flag this.)
TEST(FrameDecoder, FramesOutliveTheInputBuffer) {
  hl7::FrameDecoder decoder;
  std::string buffer = hl7::frame("KEEP ME");
  auto result = decoder.feed(buffer);
  buffer.assign(buffer.size(), 'X');
  buffer.clear();
  buffer.shrink_to_fit();
  EXPECT_EQ(result.frames, (std::vector<std::string>{"KEEP ME"}));
}
