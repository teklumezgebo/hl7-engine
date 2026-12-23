#include "hl7engine/ack.hpp"

#include <initializer_list>

namespace hl7 {

namespace {

std::string_view code_text(AckCode code) {
  switch (code) {
    case AckCode::Accept:
      return "AA";
    case AckCode::Error:
      return "AE";
    case AckCode::Reject:
      break;
  }
  return "AR";
}

// The second component of MSH-9 ("A01" in "ADT^A01^ADT_A01"), or empty if there isn't one.
std::string_view trigger_event(std::string_view message_type, char component_separator) {
  const std::size_t first = message_type.find(component_separator);
  if (first == std::string_view::npos) {
    return {};
  }
  message_type.remove_prefix(first + 1);
  return message_type.substr(0, message_type.find(component_separator));
}

std::string build_segment(std::initializer_list<std::string_view> fields, char separator) {
  std::string segment;
  for (const std::string_view field : fields) {
    segment += field;
    segment += separator;
  }
  segment.back() = '\r';  // the last field is followed by the terminator, not a separator
  return segment;
}

}  // namespace

std::string build_ack(const MshHeader& original, AckCode code, std::string_view ack_control_id,
                      std::string_view timestamp) {
  const char component = original.encoding_characters[0];
  std::string type = "ACK";
  if (const auto trigger = trigger_event(original.message_type, component); !trigger.empty()) {
    type += component;
    type += trigger;
    type += component;
    type += "ACK";
  }

  // Sender and receiver are swapped: the reply goes back the way the message came.
  const std::string msh = build_segment(
      {"MSH", original.encoding_characters, original.receiving_application,
       original.receiving_facility, original.sending_application, original.sending_facility,
       timestamp, "", type, ack_control_id, original.processing_id, original.version},
      original.field_separator);
  const std::string msa =
      build_segment({"MSA", code_text(code), original.control_id}, original.field_separator);
  return msh + msa;
}

}  // namespace hl7
