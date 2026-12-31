// Tests for parse_msh (issue #3, M0 task 3). Field numbering: design doc section 5.2.
// To work through them one at a time while implementing:
//   ctest --preset dev -R ParseMsh.ParsesEveryFieldOfTheSample
// Numbering trap: MSH-1 IS the separator, so after splitting, parts[i] is MSH-(i+1).

#include "hl7engine/msh.hpp"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

using hl7::parse_msh;

namespace {

// The MSH line of the design doc 5.2 sample, without its trailing \r.
const std::string kMsh =
    "MSH|^~\\&|REGSYS|HOSP|EHR|HOSP|20261220103000||ADT^A01^ADT_A01|MSG00001|P|2.5.1";

// Parses from a heap buffer of exactly the input's size, so ASan catches a read even one
// byte past the end. (A std::string would hide it behind its trailing '\0'.)
std::optional<hl7::MshHeader> parse_exact(std::string_view input) {
  const std::vector<char> buffer(input.begin(), input.end());
  return parse_msh(std::string_view(buffer.data(), buffer.size()));
}

}  // namespace

// ---------- happy path ----------

TEST(ParseMsh, ParsesEveryFieldOfTheSample) {
  const auto h = parse_msh(kMsh +
                           "\rEVN|A01|20261220103000\r"
                           "PID|1||123456^^^HOSP^MR||DOE^JANE^A||19800115|F\r"
                           "PV1|1|I|4WEST^401^A\r");
  ASSERT_TRUE(h.has_value());
  EXPECT_EQ(h->field_separator, '|');
  EXPECT_EQ(h->encoding_characters, "^~\\&");
  EXPECT_EQ(h->sending_application, "REGSYS");
  EXPECT_EQ(h->sending_facility, "HOSP");
  EXPECT_EQ(h->receiving_application, "EHR");
  EXPECT_EQ(h->receiving_facility, "HOSP");
  EXPECT_EQ(h->message_type, "ADT^A01^ADT_A01");
  EXPECT_EQ(h->control_id, "MSG00001");
  EXPECT_EQ(h->processing_id, "P");
  EXPECT_EQ(h->version, "2.5.1");
}

// Each field is named after its MSH number, so an off-by-one shows up as the wrong name.
TEST(ParseMsh, FieldNumbersAreNotOffByOne) {
  const auto h = parse_msh("MSH|^~\\&|f3|f4|f5|f6|f7|f8|f9|f10|f11|f12");
  ASSERT_TRUE(h.has_value());
  EXPECT_EQ(h->sending_application, "f3");
  EXPECT_EQ(h->sending_facility, "f4");
  EXPECT_EQ(h->receiving_application, "f5");
  EXPECT_EQ(h->receiving_facility, "f6");
  EXPECT_EQ(h->message_type, "f9");
  EXPECT_EQ(h->control_id, "f10");  // parts[9]
  EXPECT_EQ(h->processing_id, "f11");
  EXPECT_EQ(h->version, "f12");
}

TEST(ParseMsh, CompositeMessageTypeIsKeptWhole) {
  const auto h = parse_msh("MSH|^~\\&|A|B|C|D|||ORU^R01^ORU_R01|ID1|P|2.5.1");
  ASSERT_TRUE(h.has_value());
  EXPECT_EQ(h->message_type, "ORU^R01^ORU_R01");
}

// The ACK sends these fields back, so they stay exactly as they came: not decoded, not split.
TEST(ParseMsh, FieldsAreKeptAsSent) {
  const auto h =
      parse_msh("MSH|^~\\&|A\\T\\1~A2|B^2|C&3|D\\F\\4|||ADT^A01|MSG\\S\\1^x|P^T|2.5.1^USA");
  ASSERT_TRUE(h.has_value());
  EXPECT_EQ(h->sending_application, "A\\T\\1~A2");
  EXPECT_EQ(h->sending_facility, "B^2");
  EXPECT_EQ(h->receiving_application, "C&3");
  EXPECT_EQ(h->receiving_facility, "D\\F\\4");
  EXPECT_EQ(h->control_id, "MSG\\S\\1^x");
  EXPECT_EQ(h->processing_id, "P^T");
  EXPECT_EQ(h->version, "2.5.1^USA");
}

// ---------- delimiters come from the message ----------

TEST(ParseMsh, ReadsNonDefaultDelimiters) {
  const auto h =
      parse_msh("MSH#$%\\*#REGSYS#HOSP#EHR#CLINIC#20261220103000##ADT$A01$ADT_A01#MSG1#P#2.5.1");
  ASSERT_TRUE(h.has_value());
  EXPECT_EQ(h->field_separator, '#');
  EXPECT_EQ(h->encoding_characters, "$%\\*");
  EXPECT_EQ(h->sending_application, "REGSYS");
  EXPECT_EQ(h->receiving_facility, "CLINIC");
  EXPECT_EQ(h->message_type, "ADT$A01$ADT_A01");
  EXPECT_EQ(h->control_id, "MSG1");
  EXPECT_EQ(h->version, "2.5.1");
}

// When '#' is the separator, '|' and '^' are ordinary characters.
TEST(ParseMsh, DefaultDelimitersAreDataWhenNotDeclared) {
  const auto h = parse_msh("MSH#$%\\*#REG|SYS#HO^SP#EHR#CLINIC###ADT$A01#MSG|1#P#2.5.1");
  ASSERT_TRUE(h.has_value());
  EXPECT_EQ(h->sending_application, "REG|SYS");
  EXPECT_EQ(h->sending_facility, "HO^SP");
  EXPECT_EQ(h->control_id, "MSG|1");
}

// ---------- only the first segment is read ----------

TEST(ParseMsh, WorksWithAndWithoutTrailingCarriageReturn) {
  for (const auto& input : {kMsh, kMsh + "\r"}) {
    SCOPED_TRACE(testing::PrintToString(input));
    const auto h = parse_msh(input);
    ASSERT_TRUE(h.has_value());
    EXPECT_EQ(h->control_id, "MSG00001");
    EXPECT_EQ(h->version, "2.5.1");  // no "\r" stuck to the last field
  }
}

// A short MSH must not borrow its missing fields from the segment after it.
// Some senders end lines with \n or \r\n instead of \r (issue #6).
TEST(ParseMsh, NewlineAlsoEndsTheFirstSegment) {
  for (const std::string ending : {"\n", "\r\n"}) {
    const auto header =
        hl7::parse_msh("MSH|^~\\&|REGSYS|HOSP|EHR|HOSP|20261228||ADT^A01|MSG1|P|2.5.1" + ending +
                       "PID|1||1001||Silva^Ana" + ending);
    ASSERT_TRUE(header);
    EXPECT_EQ(header->version, "2.5.1");
  }
  // Without its message type and control ID, it is unusable. They must not come from PID.
  EXPECT_FALSE(hl7::parse_msh("MSH|^~\\&|REGSYS|20261228\nPID|1||1001||Silva^Ana|Costa^Maria"));
}

TEST(ParseMsh, DoesNotReadFieldsFromLaterSegments) {
  EXPECT_FALSE(parse_msh("MSH|^~\\&|A|B|C|D\rPID|1|2|3|4|5|6|7|8|9|10|11|12\r").has_value());
}

// ---------- optional and extra fields ----------

TEST(ParseMsh, EmptyOptionalFieldsAreEmptyStrings) {
  const auto h = parse_msh("MSH|^~\\&|||||||ADT^A01|MSG1||");
  ASSERT_TRUE(h.has_value());
  EXPECT_EQ(h->sending_application, "");
  EXPECT_EQ(h->sending_facility, "");
  EXPECT_EQ(h->receiving_application, "");
  EXPECT_EQ(h->receiving_facility, "");
  EXPECT_EQ(h->message_type, "ADT^A01");
  EXPECT_EQ(h->control_id, "MSG1");
  EXPECT_EQ(h->processing_id, "");
  EXPECT_EQ(h->version, "");
}

// Decided: only MSH-2, MSH-9 and MSH-10 are required, so the line may stop after MSH-10.
TEST(ParseMsh, MissingProcessingIdAndVersionAreEmptyStrings) {
  const auto h = parse_msh("MSH|^~\\&|A|B|C|D|||ADT^A01|MSG1");
  ASSERT_TRUE(h.has_value());
  EXPECT_EQ(h->control_id, "MSG1");
  EXPECT_EQ(h->processing_id, "");
  EXPECT_EQ(h->version, "");
}

// Decided: HL7 defines fields past MSH-12 and real senders use them, so ignore them.
TEST(ParseMsh, FieldsAfterVersionAreIgnored) {
  const auto h = parse_msh(kMsh + "|||AL|NE|USA|UNICODE UTF-8\r");
  ASSERT_TRUE(h.has_value());
  EXPECT_EQ(h->control_id, "MSG00001");
  EXPECT_EQ(h->version, "2.5.1");
}

// ---------- unusable input ----------

TEST(ParseMsh, RejectsEmptyInput) { EXPECT_FALSE(parse_msh("").has_value()); }

TEST(ParseMsh, RejectsFirstSegmentThatIsNotMsh) {
  for (const std::string_view input : {
           "PID|^~\\&|A|B|C|D|||ADT^A01|MSG1|P|2.5.1",  // right shape, wrong name
           "msh|^~\\&|A|B|C|D|||ADT^A01|MSG1|P|2.5.1",  // names are case sensitive
           " MSH|^~\\&|A|B|C|D|||ADT^A01|MSG1|P|2.5.1",
       }) {
    EXPECT_FALSE(parse_msh(input).has_value()) << input;
  }
  EXPECT_FALSE(parse_msh("PID|1\r" + kMsh).has_value());  // MSH is there, but not first
}

TEST(ParseMsh, RejectsTruncatedSegment) {
  for (const std::string_view input : {"M", "MSH", "MSH\r", "MSH|", "MSH|\r", "MSH|^~\\&"}) {
    EXPECT_FALSE(parse_exact(input).has_value()) << testing::PrintToString(input);
  }
}

TEST(ParseMsh, RejectsMissingEncodingCharacters) {
  EXPECT_FALSE(parse_msh("MSH||A|B|C|D|||ADT^A01|MSG1|P|2.5.1").has_value());
}

TEST(ParseMsh, RejectsMissingMessageType) {
  EXPECT_FALSE(parse_msh("MSH|^~\\&|A|B|C|D||||MSG1|P|2.5.1").has_value());
}

TEST(ParseMsh, RejectsMissingControlId) {
  EXPECT_FALSE(parse_msh("MSH|^~\\&|A|B|C|D|||ADT^A01||P|2.5.1").has_value());  // empty
  EXPECT_FALSE(parse_msh("MSH|^~\\&|A|B|C|D|||ADT^A01").has_value());           // absent
}

// ---------- memory safety (ASan does the checking) ----------

// Cuts the sample at every byte. It becomes usable once MSH-10 has at least one character.
TEST(ParseMsh, EveryTruncationOfTheSampleIsSafe) {
  const std::size_t control_id_start = kMsh.find("MSG00001");
  for (std::size_t len = 0; len <= kMsh.size(); ++len) {
    SCOPED_TRACE("first " + std::to_string(len) + " bytes");
    EXPECT_EQ(parse_exact(kMsh.substr(0, len)).has_value(), len > control_id_start);
  }
}

// Any byte can turn up as the separator, including \0, \r and 0x80-0xFF.
TEST(ParseMsh, AnyByteAfterMshIsSafe) {
  for (int b = 0; b < 256; ++b) {
    SCOPED_TRACE("byte " + std::to_string(b));
    const char c = static_cast<char>(b);
    EXPECT_FALSE(parse_exact(std::string("MSH") + c).has_value());
    EXPECT_FALSE(parse_exact(std::string("MSH") + std::string(20, c)).has_value());
  }
}
