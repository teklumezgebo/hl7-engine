// Tests for Message (issues #14, #15 and #16). Rules: design doc M1, sections 6.3 and 6.4.
// To work through them one at a time while implementing:
//   ctest --preset dev -R MessageParse.FindsEverySegmentInOrder
// The escape codes themselves are tested in escape_test.cpp.

#include "hl7engine/message.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using hl7::Message;
using hl7::Value;

namespace {

using Lines = std::vector<std::size_t>;

// The M0 design doc 5.2 sample.
const std::string kSample =
    "MSH|^~\\&|REGSYS|HOSP|EHR|HOSP|20261220103000||ADT^A01^ADT_A01|MSG00001|P|2.5.1\r"
    "EVN|A01|20261220103000\r"
    "PID|1||123456^^^HOSP^MR||DOE^JANE^A||19800115|F\r"
    "PV1|1|I|4WEST^401^A\r";

const std::string kMsh = "MSH|^~\\&|LAB\r";

// Everything at once: repeated segments and fields, subcomponents, bad and blank lines,
// a second MSH line, and separators with nothing between them.
const std::string kBusy =
    "MSH|^~\\&|LAB\r\n"
    "PID|1||111^^^HOSP&1.2.3~222^^^LAB||DOE^JANE\r\n"
    "OBX|1|NM|GLU||5.4\n"
    "not a segment\r"
    "\r"
    "OBX|2|TX|NOTE||a&b^c~~d&^\r"
    "MSH|^~\\&|SECOND\r"
    "ZPI|~|^|&|\"\"";

// Fails the test (by throwing) if the text can't be parsed.
Message parsed(std::string text) { return Message::parse(std::move(text)).value(); }

void expect_paths_agree(const Message& msg) {
  for (const Value& value : msg.values()) {
    EXPECT_FALSE(value.text.empty()) << value.path;
    EXPECT_EQ(msg.get(value.path), value.text) << value.path;
  }
}

}  // namespace

// ---------- #14: segments ----------

// Compares every value, so a missing, extra, misplaced or misnumbered one shows up.
TEST(MessageParse, FindsEverySegmentInOrder) {
  const std::vector<Value> expected = {
      {"MSH-1", "|"},
      {"MSH-2", "^~\\&"},
      {"MSH-3", "REGSYS"},
      {"MSH-4", "HOSP"},
      {"MSH-5", "EHR"},
      {"MSH-6", "HOSP"},
      {"MSH-7", "20261220103000"},
      {"MSH-9.1", "ADT"},
      {"MSH-9.2", "A01"},
      {"MSH-9.3", "ADT_A01"},
      {"MSH-10", "MSG00001"},
      {"MSH-11", "P"},
      {"MSH-12", "2.5.1"},
      {"EVN-1", "A01"},
      {"EVN-2", "20261220103000"},
      {"PID-1", "1"},
      {"PID-3.1", "123456"},
      {"PID-3.4", "HOSP"},
      {"PID-3.5", "MR"},
      {"PID-5.1", "DOE"},
      {"PID-5.2", "JANE"},
      {"PID-5.3", "A"},
      {"PID-7", "19800115"},
      {"PID-8", "F"},
      {"PV1-1", "1"},
      {"PV1-2", "I"},
      {"PV1-3.1", "4WEST"},
      {"PV1-3.2", "401"},
      {"PV1-3.3", "A"},
  };
  const Message msg = parsed(kSample);
  const auto actual = msg.values();
  ASSERT_EQ(actual.size(), expected.size());
  for (std::size_t i = 0; i < expected.size(); ++i) {
    EXPECT_EQ(actual[i].path, expected[i].path);
    EXPECT_EQ(actual[i].text, expected[i].text) << expected[i].path;
  }
  EXPECT_TRUE(msg.bad_lines().empty());
}

TEST(MessageParse, KeepsRepeatedSegmentsInOrder) {
  const Message msg = parsed(kMsh + "OBX|1|first\rNTE|1\rOBX|2|second\rOBX|3|third\r");
  EXPECT_EQ(msg.count("OBX"), 3u);
  EXPECT_EQ(msg.raw("OBX[1]-2"), "first");
  EXPECT_EQ(msg.raw("OBX[2]-2"), "second");
  EXPECT_EQ(msg.raw("OBX[3]-2"), "third");
}

TEST(MessageParse, AcceptsEveryLineEnding) {
  for (const std::string end : {"\r", "\n", "\r\n"}) {
    for (const std::string& last : {std::string(), end}) {
      SCOPED_TRACE(testing::PrintToString(end) + ", then " + testing::PrintToString(last));
      const Message msg = parsed("MSH|^~\\&|LAB" + end + "PID|1||42" + end + "PV1|1|I" + last);
      EXPECT_EQ(msg.raw("MSH-3"), "LAB");
      EXPECT_EQ(msg.raw("PID-3"), "42");
      EXPECT_EQ(msg.raw("PV1-2"), "I");
      EXPECT_TRUE(msg.bad_lines().empty());
    }
  }
}

TEST(MessageParse, SkipsBlankLinesButCountsThem) {
  const Message msg = parsed(kMsh + "\r\rPID|1\rbad\r");
  EXPECT_EQ(msg.count("PID"), 1u);
  EXPECT_EQ(msg.bad_lines(), Lines{5});
}

TEST(MessageParse, CountsCrLfAsOneLineEnd) {
  EXPECT_EQ(parsed("MSH|^~\\&|LAB\r\n\r\nbad\r\nPID|1\r\nbad").bad_lines(), (Lines{3, 5}));
}

TEST(MessageParse, ReportsLinesThatAreNotSegments) {
  for (const std::string line : {"pid|1", "PIDX|1", "PI|1", "1ID|1", "P-D|1", "PID^1", "|1", " "}) {
    SCOPED_TRACE(line);
    const Message msg = parsed(kMsh + line + "\rPV1|1|I\r");
    EXPECT_EQ(msg.bad_lines(), Lines{2});
    EXPECT_EQ(msg.values().size(), 5u);  // MSH-1 to MSH-3, PV1-1 and PV1-2
    EXPECT_EQ(msg.raw("PV1-2"), "I");
  }
}

// A line break inside a note cuts the note short. The rest must not be lost silently.
TEST(MessageParse, LineBreakInsideAValueIsReported) {
  const Message msg = parsed(kMsh + "NTE|1||Call the\nward first\rPV1|1\r");
  EXPECT_EQ(msg.raw("NTE-3"), "Call the");
  EXPECT_EQ(msg.bad_lines(), Lines{3});
  EXPECT_EQ(msg.count("PV1"), 1u);
}

TEST(MessageParse, KeepsUnknownAndEmptySegments) {
  const Message msg = parsed(kMsh + "ZPI|x\rZ99|y\rPID\rPV1|\r");
  EXPECT_EQ(msg.raw("ZPI-1"), "x");
  EXPECT_EQ(msg.raw("Z99-1"), "y");
  EXPECT_EQ(msg.count("PID"), 1u);
  EXPECT_EQ(msg.raw("PID-1"), "");
  EXPECT_EQ(msg.count("PV1"), 1u);
  EXPECT_TRUE(msg.bad_lines().empty());
}

TEST(MessageParse, RejectsTextWithoutAUsableMshLine) {
  for (const std::string text :
       {"", "M", "MSH", "MSH\r", "MSH\nPID|1", "MSH|", "MSH||LAB", "MSH|\rPID|1",
        "PID|1\rMSH|^~\\&|", "\rMSH|^~\\&|LAB", "msh|^~\\&|LAB"}) {
    EXPECT_FALSE(Message::parse(text).has_value()) << testing::PrintToString(text);
  }
}

TEST(MessageParse, AcceptsTheShortestMshLine) {
  const Message msg = parsed("MSH|^");
  EXPECT_EQ(msg.raw("MSH-1"), "|");
  EXPECT_EQ(msg.raw("MSH-2"), "^");
}

// Short enough to be stored inside the std::string itself, where a pointer or view into the
// text would go stale when the Message moves.
TEST(MessageParse, CopiesAndMovesOutliveTheOriginal) {
  const std::string text = "MSH|^~\\&\rPID|7";
  std::optional<Message> original = Message::parse(text);
  ASSERT_TRUE(original.has_value());
  const Message copy = *original;
  const Message moved = std::move(*original);
  original.reset();
  EXPECT_EQ(copy.raw("PID-1"), "7");
  EXPECT_EQ(moved.raw("PID-1"), "7");
}

TEST(MessageParse, SurvivesBeingCutOffAtEveryByte) {
  for (const std::string& text : {kSample, kBusy}) {
    for (std::size_t length = 0; length <= text.size(); ++length) {
      SCOPED_TRACE(length);
      const auto msg = Message::parse(text.substr(0, length));
      ASSERT_EQ(msg.has_value(), length >= 5);  // "MSH|^"
      if (msg) {
        expect_paths_agree(*msg);
      }
    }
  }
}

// ---------- #14: separators ----------

TEST(MessageSeparators, ComeFromTheMessage) {
  const Message msg = parsed("MSH#*@!%#LAB\rPID#1##11*A%B@22*C#x|y^z~w&v\r");
  EXPECT_EQ(msg.get("MSH-1"), "#");
  EXPECT_EQ(msg.get("MSH-2"), "*@!%");
  EXPECT_EQ(msg.get("MSH-3"), "LAB");
  EXPECT_EQ(msg.get("PID-3[1].1"), "11");
  EXPECT_EQ(msg.get("PID-3[1].2.1"), "A");
  EXPECT_EQ(msg.get("PID-3[1].2.2"), "B");
  EXPECT_EQ(msg.get("PID-3[2].2"), "C");
  EXPECT_EQ(msg.get("PID-4"), "x|y^z~w&v");  // the usual characters are plain text here
}

// The zero byte is there because it is a tempting stand-in for "no separator".
TEST(MessageSeparators, MissingOnesAreNeverSplitOn) {
  const std::string field = std::string("a~b&c") + '\0' + "d";
  const Message msg = parsed("MSH|^\rPID|" + field + "^second\r");
  EXPECT_EQ(msg.count("PID-1"), 1u);
  EXPECT_EQ(msg.get("PID-1.1"), field);
  EXPECT_EQ(msg.get("PID-1.2"), "second");
  EXPECT_EQ(msg.values().size(), 4u);  // MSH-1, MSH-2 and the two above
}

TEST(MessageSeparators, ExtraOnesAreIgnored) {
  const Message msg = parsed("MSH|^~\\&#|LAB\rPID|a#b\r");
  EXPECT_EQ(msg.get("MSH-2"), "^~\\&#");
  EXPECT_EQ(msg.get("PID-1"), "a#b");
}

// ---------- #15: get and raw ----------

TEST(MessagePaths, ReadsThePatientsName) {
  const Message msg = parsed(kSample);
  EXPECT_EQ(msg.get("PID-5.1"), "DOE");
  EXPECT_EQ(msg.get("PID-5.2"), "JANE");
}

// Each field holds its own number, so an off-by-one shows up as the wrong name.
TEST(MessagePaths, FieldNumbersAreNotOffByOne) {
  const Message msg = parsed("MSH|^~\\&|f3|f4|f5|f6|f7|f8|f9a^f9b|f10\rPID|f1|f2|f3\r");
  EXPECT_EQ(msg.get("MSH-3"), "f3");
  EXPECT_EQ(msg.get("MSH-9.2"), "f9b");
  EXPECT_EQ(msg.get("MSH-10"), "f10");
  EXPECT_EQ(msg.get("PID-1"), "f1");
  EXPECT_EQ(msg.get("PID-3"), "f3");
}

// MSH-2 lists the separators, so splitting it like any other field would tear it apart.
TEST(MessagePaths, MshOneAndTwoAreNeverSplit) {
  const Message msg = parsed(kSample);
  for (const std::string rest : {"", "[1]", ".1", "[1].1.1"}) {
    SCOPED_TRACE(rest);
    EXPECT_EQ(msg.get("MSH-1" + rest), "|");
    EXPECT_EQ(msg.raw("MSH-1" + rest), "|");
    EXPECT_EQ(msg.get("MSH-2" + rest), "^~\\&");
    EXPECT_EQ(msg.raw("MSH-2" + rest), "^~\\&");
  }
  EXPECT_EQ(msg.get("MSH-2[2]"), "");
  EXPECT_EQ(msg.get("MSH-2.2"), "");
  EXPECT_EQ(msg.count("MSH-1"), 1u);
  EXPECT_EQ(msg.count("MSH-2"), 1u);
}

TEST(MessagePaths, ReadsEveryLevel) {
  const Message msg = parsed(kMsh + "OBX|x\rOBX|a&b^c~d&e^f&g\r");
  EXPECT_EQ(msg.get("OBX[2]-1[1].1.2"), "b");
  EXPECT_EQ(msg.get("OBX[2]-1[1].2.1"), "c");
  EXPECT_EQ(msg.get("OBX[2]-1[2].1.1"), "d");
  EXPECT_EQ(msg.get("OBX[2]-1[2].2.2"), "g");
  EXPECT_EQ(msg.raw("OBX[2]-1[2].2.2"), "g");
}

TEST(MessagePaths, GetTakesTheFirstWhenANumberIsLeftOut) {
  const Message msg = parsed(kMsh + "OBX|a&b^c~d&e^f&g\rOBX|x\r");
  EXPECT_EQ(msg.get("OBX-1"), "a");
  EXPECT_EQ(msg.get("OBX-1[2]"), "d");
  EXPECT_EQ(msg.get("OBX-1.2"), "c");
  EXPECT_EQ(msg.get("OBX-1[2].2"), "f");
  EXPECT_EQ(msg.get("OBX[2]-1"), "x");
}

// "All of it" only works for numbers left out at the end. The second component of every
// repetition isn't one piece of text, so a gap in the middle means the first.
TEST(MessagePaths, RawTakesAllOfItWhenANumberIsLeftOutAtTheEnd) {
  const Message msg = parsed(kMsh + "OBX|a&b^c~d&e^f&g\rOBX|x\r");
  EXPECT_EQ(msg.raw("OBX-1"), "a&b^c~d&e^f&g");
  EXPECT_EQ(msg.raw("OBX-1[2]"), "d&e^f&g");
  EXPECT_EQ(msg.raw("OBX-1[2].2"), "f&g");
  EXPECT_EQ(msg.raw("OBX-1.1"), "a&b");
  EXPECT_EQ(msg.raw("OBX-1.2"), "c");  // not "c~d&e"
  EXPECT_EQ(msg.raw("OBX-1.1.2"), "b");
  EXPECT_EQ(msg.raw("OBX[2]-1"), "x");
}

TEST(MessagePaths, RawKeepsEscapeCodesAsSent) {
  EXPECT_EQ(parsed(kMsh + "NTE|Smith \\T\\ Sons\r").raw("NTE-1"), "Smith \\T\\ Sons");
}

TEST(MessagePaths, WhatIsNotInTheMessageIsEmpty) {
  const Message msg = parsed(kSample);
  for (const std::string path : {"ZZZ-1", "PID[2]-1", "PID-2", "PID-19", "PID-5[2]", "PID-5.9",
                                 "PID-5.1.2", "PID-3.2", "PID-1000000", "MSH-13"}) {
    EXPECT_EQ(msg.get(path), "") << path;
    EXPECT_EQ(msg.raw(path), "") << path;
  }
}

TEST(MessagePaths, EmptyFieldsKeepTheirPlace) {
  const Message msg = parsed(kMsh + "PID||||d||^^c\r");
  EXPECT_EQ(msg.get("PID-1"), "");
  EXPECT_EQ(msg.get("PID-4"), "d");
  EXPECT_EQ(msg.get("PID-6"), "");  // the first component, which is empty
  EXPECT_EQ(msg.get("PID-6.3"), "c");
}

// "" means "delete the old value". An empty field means "not sent, keep what you have".
TEST(MessagePaths, TwoQuoteMarksAreNotTheSameAsEmpty) {
  const Message msg = parsed(kMsh + "PID|\"\"||x\r");
  EXPECT_EQ(msg.get("PID-1"), "\"\"");
  EXPECT_EQ(msg.count("PID-1"), 1u);
  EXPECT_EQ(msg.get("PID-2"), "");
}

TEST(MessagePaths, PassesUnusualBytesOnUnchanged) {
  const std::string bytes = std::string("caf\xE9 \xFF\t") + '\0' + "end";
  EXPECT_EQ(parsed(kMsh + "NTE|" + bytes + "|x\r").get("NTE-1"), bytes);
}

TEST(MessagePaths, InvalidPathsThrow) {
  const Message msg = parsed(kSample);
  for (const std::string path : {"",
                                 "PID",
                                 "PID[1]",
                                 "PID5",
                                 "PID-",
                                 "PID--5",
                                 "PID-x",
                                 "PID-+5",
                                 "PID- 5",
                                 "PID-5 ",
                                 " PID-5",
                                 "pid-5",
                                 "PIDX-5",
                                 "PI-5",
                                 "PID-0",
                                 "PID[0]-5",
                                 "PID-5[0]",
                                 "PID-5.0",
                                 "PID-5.1.0",
                                 "PID[]-5",
                                 "PID[1-5",
                                 "PID-5[]",
                                 "PID-5[1",
                                 "PID-5]",
                                 "PID-5.",
                                 "PID-5.1.",
                                 "PID-5..1",
                                 "PID-5.1.1.1",
                                 "PID-5.1[1]",
                                 "PID-5[1][1]",
                                 "PID-99999999999999999999999"}) {
    EXPECT_THROW((void)msg.get(path), std::invalid_argument) << path;
    EXPECT_THROW((void)msg.raw(path), std::invalid_argument) << path;
  }
  // A mistake in the path is reported even when the message has no such segment.
  EXPECT_THROW((void)msg.get("ZZZ-0"), std::invalid_argument);
}

// ---------- #16: escapes ----------

TEST(MessageEscapes, GetDecodesAndRawDoesNot) {
  const Message msg = parsed(kMsh + "NTE|Smith \\T\\ Sons^a\\X0D\\b\r");
  EXPECT_EQ(msg.get("NTE-1"), "Smith & Sons");
  EXPECT_EQ(msg.get("NTE-1.2"), "a\rb");
  EXPECT_EQ(msg.raw("NTE-1"), "Smith \\T\\ Sons^a\\X0D\\b");
}

// Decoding before cutting would turn each of these into a real separator.
TEST(MessageEscapes, ADecodedSeparatorNeverSplitsAValue) {
  const Message msg = parsed(kMsh + "NTE|a\\F\\b\\S\\c\\T\\d\\R\\e\\X7C\\f|next\r");
  EXPECT_EQ(msg.get("NTE-1"), "a|b^c&d~e|f");
  EXPECT_EQ(msg.get("NTE-1.2"), "");
  EXPECT_EQ(msg.get("NTE-2"), "next");
  EXPECT_EQ(msg.count("NTE-1"), 1u);
}

TEST(MessageEscapes, UseTheSeparatorsOfTheMessage) {
  const Message msg = parsed("MSH#*@!%#LAB\rNTE#!F!!S!!T!!R!!E!#\\T\\\r");
  EXPECT_EQ(msg.get("NTE-1"), "#*%@!");
  EXPECT_EQ(msg.get("NTE-2"), "\\T\\");
}

TEST(MessageEscapes, StayAsTheyAreWithoutAnEscapeCharacter) {
  EXPECT_EQ(parsed("MSH|^~\rNTE|\\S\\\r").get("NTE-1"), "\\S\\");
}

// This MSH-2 happens to contain \F\, but it is a list of characters, not text with a code in it.
TEST(MessageEscapes, MshTwoIsNeverDecoded) {
  const Message msg = parsed("MSH|^~\\F\\|LAB\r");
  EXPECT_EQ(msg.get("MSH-2"), "^~\\F\\");
  EXPECT_EQ(msg.values()[1].text, "^~\\F\\");
}

TEST(MessageEscapes, ValuesAreDecodedToo) {
  const Message msg = parsed(kMsh + "NTE|a\\T\\b^\\H\\c\r");
  const auto values = msg.values();
  ASSERT_EQ(values.size(), 5u);
  EXPECT_EQ(values[3], (Value{"NTE-1.1", "a&b"}));
  EXPECT_EQ(values[4], (Value{"NTE-1.2", "\\H\\c"}));
  expect_paths_agree(msg);
}

// ---------- #15: count ----------

TEST(MessageCount, CountsSegmentsAndRepetitions) {
  const Message msg = parsed(kMsh + "PID|1||111~222~333\rOBX|a\rOBX|a~b\r");
  EXPECT_EQ(msg.count("PID"), 1u);
  EXPECT_EQ(msg.count("OBX"), 2u);
  EXPECT_EQ(msg.count("PID-1"), 1u);
  EXPECT_EQ(msg.count("PID-3"), 3u);
  EXPECT_EQ(msg.count("OBX-1"), 1u);  // the first OBX
  EXPECT_EQ(msg.count("OBX[2]-1"), 2u);
}

TEST(MessageCount, IsZeroWhenThereAreNone) {
  const Message msg = parsed(kSample);
  EXPECT_EQ(msg.count("OBX"), 0u);
  EXPECT_EQ(msg.count("OBX-5"), 0u);
  EXPECT_EQ(msg.count("PID[2]-3"), 0u);
  EXPECT_EQ(msg.count("PID-2"), 0u);  // there, but empty
  EXPECT_EQ(msg.count("PID-19"), 0u);
}

// An empty repetition still has a number, so a loop up to count() must reach the ones after it.
TEST(MessageCount, CountsEmptyRepetitions) {
  EXPECT_EQ(parsed(kMsh + "PID|a~~c\r").count("PID-1"), 3u);
  EXPECT_EQ(parsed(kMsh + "PID|~\r").count("PID-1"), 2u);
}

TEST(MessageCount, OnlyTakesASegmentOrAField) {
  const Message msg = parsed(kSample);
  for (const std::string path : {"", "pid", "PID5", "PID[1]", "PID-0", "PID-3[1]", "PID-3.1"}) {
    EXPECT_THROW((void)msg.count(path), std::invalid_argument) << path;
  }
}

// ---------- #15: values ----------

// A number is only shown where there is more than one to choose from.
TEST(MessageValues, NamesEachValueWithTheShortestPath) {
  const std::vector<Value> expected = {
      {"MSH[1]-1", "|"},         {"MSH[1]-2", "^~\\&"},
      {"MSH[1]-3", "LAB"},       {"PID-1", "1"},
      {"PID-3[1].1", "111"},     {"PID-3[1].4.1", "HOSP"},
      {"PID-3[1].4.2", "1.2.3"}, {"PID-3[2].1", "222"},
      {"PID-3[2].4", "LAB"},     {"PID-5.1", "DOE"},
      {"PID-5.2", "JANE"},       {"OBX[1]-1", "1"},
      {"OBX[1]-2", "NM"},        {"OBX[1]-3", "GLU"},
      {"OBX[1]-5", "5.4"},       {"OBX[2]-1", "2"},
      {"OBX[2]-2", "TX"},        {"OBX[2]-3", "NOTE"},
      {"OBX[2]-5[1].1.1", "a"},  {"OBX[2]-5[1].1.2", "b"},
      {"OBX[2]-5[1].2", "c"},    {"OBX[2]-5[3].1.1", "d"},
      {"MSH[2]-1", "|"},         {"MSH[2]-2", "^~\\&"},
      {"MSH[2]-3", "SECOND"},    {"ZPI-4", "\"\""},
  };
  const Message msg = parsed(kBusy);
  const auto actual = msg.values();
  ASSERT_EQ(actual.size(), expected.size());
  for (std::size_t i = 0; i < expected.size(); ++i) {
    EXPECT_EQ(actual[i].path, expected[i].path);
    EXPECT_EQ(actual[i].text, expected[i].text) << expected[i].path;
  }
  EXPECT_EQ(msg.bad_lines(), (Lines{4}));
}

TEST(MessageValues, EveryPathGivesTheSameValueThroughGet) {
  expect_paths_agree(parsed(kSample));
  expect_paths_agree(parsed(kBusy));
  expect_paths_agree(parsed("MSH#*@!%#LAB\rPID#1##11*A%B@22*C#x|y^z~w&v\r"));
}
