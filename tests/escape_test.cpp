// Tests for unescape (issue #16). Rules: design doc M1, sections 5.3 and 6.5.
// How Message uses it is tested in message_test.cpp (MessageEscapes).
//   ctest --preset dev -R 'Unescape|MessageEscapes'

#include "hl7engine/escape.hpp"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

using hl7::Separators;

namespace {

const Separators kUsual = {'|', '^', '~', '\\', '&'};

// Decodes from a heap buffer of exactly the input's size, so ASan catches a read even one byte
// past the end.
std::string decode(std::string_view value, const Separators& separators = kUsual) {
  const std::vector<char> buffer(value.begin(), value.end());
  return hl7::unescape(std::string_view(buffer.data(), buffer.size()), separators);
}

}  // namespace

// ---------- separator codes ----------

TEST(Unescape, DecodesEachSeparatorCode) {
  EXPECT_EQ(decode("\\F\\"), "|");
  EXPECT_EQ(decode("\\S\\"), "^");
  EXPECT_EQ(decode("\\T\\"), "&");
  EXPECT_EQ(decode("\\R\\"), "~");
  EXPECT_EQ(decode("\\E\\"), "\\");
}

TEST(Unescape, KeepsTheTextAroundCodes) {
  EXPECT_EQ(decode("Smith \\T\\ Sons"), "Smith & Sons");
  EXPECT_EQ(decode("\\T\\a\\F\\\\S\\b\\R\\"), "&a|^b~");
}

TEST(Unescape, LeavesTextWithoutCodesAlone) {
  EXPECT_EQ(decode(""), "");
  EXPECT_EQ(decode("DOE"), "DOE");
  EXPECT_EQ(decode("F S T R E X0D"), "F S T R E X0D");
}

TEST(Unescape, UsesTheMessagesOwnSeparators) {
  const Separators own = {'#', '*', '@', '!', '%'};
  EXPECT_EQ(decode("!F!!S!!T!!R!!E!", own), "#*%@!");
  EXPECT_EQ(decode("\\T\\", own), "\\T\\");  // the usual escape character is plain text here
}

// The result of a code is never read as part of another code.
TEST(Unescape, DecodesOnlyOnce) {
  EXPECT_EQ(decode("\\E\\T\\E\\"), "\\T\\");
  EXPECT_EQ(decode("\\X5C\\T\\X5C\\"), "\\T\\");
}

// ---------- hex codes ----------

TEST(Unescape, DecodesHexBytes) {
  EXPECT_EQ(decode("\\X41\\"), "A");
  EXPECT_EQ(decode("a\\X0D0A\\b"), "a\r\nb");
  EXPECT_EQ(decode("\\Xc3A9\\"), "\xC3\xA9");  // small and capital digits
  EXPECT_EQ(decode("\\X00FF\\"), std::string("\0\xFF", 2));
}

TEST(Unescape, LeavesInvalidHexAsItIs) {
  for (const std::string text : {"\\X\\", "\\X4\\", "\\X414\\", "\\XG1\\", "\\X4G\\", "\\X 41\\",
                                 "\\X+4\\", "\\X-1\\", "\\X0x\\", "\\X41 \\", "\\x41\\"}) {
    EXPECT_EQ(decode(text), text);
  }
}

// ---------- codes that stay as they are ----------

TEST(Unescape, LeavesUnknownCodesAsTheyAre) {
  for (const std::string text :
       {"\\H\\", "\\N\\", "\\.br\\", "\\Z1\\", "\\f\\", "\\FF\\", "\\\\"}) {
    EXPECT_EQ(decode(text), text);
  }
  EXPECT_EQ(decode("\\H\\urgent\\N\\ \\T\\ now"), "\\H\\urgent\\N\\ & now");
}

// The second \ ends the unknown code, so it can't also start the next one. Otherwise the
// highlighted letter T would turn into &.
TEST(Unescape, ReadsCodesInPairs) { EXPECT_EQ(decode("\\H\\T\\N\\"), "\\H\\T\\N\\"); }

TEST(Unescape, LeavesUnfinishedCodesAsTheyAre) {
  for (const std::string text : {"\\", "a\\", "\\T", "\\X41", "50\\60"}) {
    EXPECT_EQ(decode(text), text);
  }
  EXPECT_EQ(decode("\\T\\ and \\T"), "& and \\T");
}

// ---------- separators the message doesn't declare ----------

TEST(Unescape, DecodesNothingWithoutAnEscapeCharacter) {
  const Separators none = {'|', '^', '~', std::nullopt, std::nullopt};
  const std::string text = std::string("\\F\\ ") + '\0' + "F" + '\0';
  EXPECT_EQ(decode(text, none), text);
}

TEST(Unescape, LeavesTheCodeOfAMissingSeparatorAsItIs) {
  const Separators no_subcomponent = {'|', '^', '~', '\\', std::nullopt};
  EXPECT_EQ(decode("\\T\\ \\S\\", no_subcomponent), "\\T\\ ^");
}

// ---------- safety ----------

TEST(Unescape, SurvivesBeingCutOffAtEveryByte) {
  const std::string text = "a\\T\\b\\X0D0A\\c\\H\\d\\E\\\\X4\\";
  for (std::size_t length = 0; length <= text.size(); ++length) {
    EXPECT_LE(decode(text.substr(0, length)).size(), length);
  }
}
