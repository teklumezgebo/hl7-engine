// Tests for build_ack (issue #5, M0 task 4). Reply format: design doc section 5.3.
// To work through them one at a time while implementing:
//   ctest --preset dev -R BuildAck.BuildsTheSampleAck
// The end-to-end criteria of issue #5 need the journal (#4) and the server (#1), so they
// are not covered here.

#include "hl7engine/ack.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "hl7engine/msh.hpp"

using hl7::AckCode;
using hl7::build_ack;

namespace {

constexpr std::string_view kAckId = "ACK1";
constexpr std::string_view kTime = "20261220103001";

// Every field has its own value, so a field copied from the wrong place shows up by name.
hl7::MshHeader sample_header() {
  hl7::MshHeader h;
  h.sending_application = "from-app";
  h.sending_facility = "from-fac";
  h.receiving_application = "to-app";
  h.receiving_facility = "to-fac";
  h.message_type = "ADT^A01^ADT_A01";
  h.control_id = "MSG00001";
  h.processing_id = "P";
  h.version = "2.5.1";
  return h;
}

// Splits without using parse_msh, so these tests don't depend on it being right.
std::vector<std::string> split(const std::string& text, char separator) {
  std::vector<std::string> parts(1);
  for (const char c : text) {
    if (c == separator) {
      parts.emplace_back();
    } else {
      parts.back() += c;
    }
  }
  return parts;
}

// Fields of one reply segment (0 = MSH, 1 = MSA). In MSH, [i] is MSH-(i+1). In MSA, [i] is MSA-i.
// Returns blanks for anything missing, so a wrong reply fails a check instead of crashing.
std::vector<std::string> fields(const std::string& ack, std::size_t segment, char separator = '|') {
  auto segments = split(ack, '\r');
  segments.resize(std::max<std::size_t>(segments.size(), 2));
  auto result = split(segments[segment], separator);
  result.resize(std::max<std::size_t>(result.size(), 12));
  return result;
}

}  // namespace

// ---------- the whole reply ----------

// The exact bytes of the design doc 5.3 example.
TEST(BuildAck, BuildsTheSampleAck) {
  const auto original = hl7::parse_msh(
      "MSH|^~\\&|REGSYS|HOSP|EHR|HOSP|20261220103000||ADT^A01^ADT_A01|MSG00001|P|2.5.1\r");
  ASSERT_TRUE(original.has_value());
  EXPECT_EQ(build_ack(*original, AckCode::Accept, kAckId, kTime),
            "MSH|^~\\&|EHR|HOSP|REGSYS|HOSP|20261220103001||ACK^A01^ACK|ACK1|P|2.5.1\r"
            "MSA|AA|MSG00001\r");
}

TEST(BuildAck, EverySegmentEndsWithCarriageReturn) {
  const std::string ack = build_ack(sample_header(), AckCode::Accept, kAckId, kTime);
  ASSERT_FALSE(ack.empty());
  EXPECT_EQ(ack.back(), '\r');
  EXPECT_EQ(std::count(ack.begin(), ack.end(), '\r'), 2);  // MSH and MSA
  EXPECT_EQ(std::count(ack.begin(), ack.end(), '\n'), 0);
}

// ---------- MSH fields ----------

TEST(BuildAck, SwapsSenderAndReceiver) {
  const auto msh = fields(build_ack(sample_header(), AckCode::Accept, kAckId, kTime), 0);
  EXPECT_EQ(msh[2], "to-app");    // MSH-3
  EXPECT_EQ(msh[3], "to-fac");    // MSH-4
  EXPECT_EQ(msh[4], "from-app");  // MSH-5
  EXPECT_EQ(msh[5], "from-fac");  // MSH-6
}

TEST(BuildAck, UsesTheGivenTimestampAndControlId) {
  const auto msh =
      fields(build_ack(sample_header(), AckCode::Accept, "NEW-ID", "20270101000000"), 0);
  EXPECT_EQ(msh[6], "20270101000000");  // MSH-7
  EXPECT_EQ(msh[9], "NEW-ID");          // MSH-10, not the original's
}

TEST(BuildAck, MessageTypeCarriesTheTriggerEvent) {
  for (const auto& [type, expected] : std::vector<std::pair<std::string, std::string>>{
           {"ADT^A01^ADT_A01", "ACK^A01^ACK"},
           {"ORU^R01^ORU_R01", "ACK^R01^ACK"},
           {"ADT^A08", "ACK^A08^ACK"},  // no third component
       }) {
    SCOPED_TRACE(type);
    auto h = sample_header();
    h.message_type = type;
    EXPECT_EQ(fields(build_ack(h, AckCode::Accept, kAckId, kTime), 0)[8], expected);
  }
}

// Decided: with no trigger event to copy, MSH-9 is plain "ACK" rather than "ACK^^ACK".
TEST(BuildAck, MessageTypeWithoutTriggerEventIsJustAck) {
  for (const std::string_view type : {"", "ADT", "ADT^", "ADT^^ADT_A01"}) {
    SCOPED_TRACE(type);
    auto h = sample_header();
    h.message_type = type;
    EXPECT_EQ(fields(build_ack(h, AckCode::Reject, kAckId, kTime), 0)[8], "ACK");
  }
}

TEST(BuildAck, CopiesProcessingIdAndVersion) {
  auto h = sample_header();
  h.processing_id = "T";
  h.version = "2.3";
  const auto msh = fields(build_ack(h, AckCode::Accept, kAckId, kTime), 0);
  EXPECT_EQ(msh[10], "T");    // MSH-11
  EXPECT_EQ(msh[11], "2.3");  // MSH-12
}

// A blank field must still take up its place, or every field after it moves.
TEST(BuildAck, BlankFieldsKeepTheirPlace) {
  auto h = sample_header();
  h.sending_facility = "";
  h.receiving_application = "";
  h.processing_id = "";
  EXPECT_EQ(build_ack(h, AckCode::Accept, kAckId, kTime),
            "MSH|^~\\&||to-fac|from-app||20261220103001||ACK^A01^ACK|ACK1||2.5.1\r"
            "MSA|AA|MSG00001\r");
}

// ---------- MSA fields ----------

TEST(BuildAck, WritesTheCodeForEachOutcome) {
  for (const auto& [code, expected] : std::vector<std::pair<AckCode, std::string>>{
           {AckCode::Accept, "AA"}, {AckCode::Error, "AE"}, {AckCode::Reject, "AR"}}) {
    const auto msa = fields(build_ack(sample_header(), code, kAckId, kTime), 1);
    EXPECT_EQ(msa[0], "MSA");
    EXPECT_EQ(msa[1], expected);
  }
}

TEST(BuildAck, EchoesTheOriginalControlId) {
  auto h = sample_header();
  h.control_id = "THEIR-ID";
  EXPECT_EQ(fields(build_ack(h, AckCode::Accept, kAckId, kTime), 1)[2], "THEIR-ID");
}

// ---------- delimiters come from the original message ----------

TEST(BuildAck, UsesTheOriginalDelimiters) {
  const auto original = hl7::parse_msh(
      "MSH#$%\\*#REGSYS#HOSP#EHR#CLINIC#20261220103000##ADT$A01$ADT_A01#MSG1#P#2.5.1");
  ASSERT_TRUE(original.has_value());
  EXPECT_EQ(build_ack(*original, AckCode::Accept, kAckId, kTime),
            "MSH#$%\\*#EHR#CLINIC#REGSYS#HOSP#20261220103001##ACK$A01$ACK#ACK1#P#2.5.1\r"
            "MSA#AA#MSG1\r");
}

// When '$' separates components, '^' is ordinary text, so there is no trigger event here.
TEST(BuildAck, DefaultComponentSeparatorIsDataWhenNotDeclared) {
  auto h = sample_header();
  h.encoding_characters = "$%\\*";
  h.message_type = "ADT^A01";
  EXPECT_EQ(fields(build_ack(h, AckCode::Accept, kAckId, kTime), 0)[8], "ACK");
}

// ---------- rejecting an unparseable message ----------

TEST(BuildAck, DefaultHeaderBuildsARejectionParseMshCanRead) {
  const std::string ack = build_ack(hl7::MshHeader{}, AckCode::Reject, kAckId, kTime);
  EXPECT_EQ(ack,
            "MSH|^~\\&|||||20261220103001||ACK|ACK1||\r"
            "MSA|AR|\r");
  const auto header = hl7::parse_msh(ack);
  ASSERT_TRUE(header.has_value());
  EXPECT_EQ(header->message_type, "ACK");
  EXPECT_EQ(header->control_id, "ACK1");
}
