#include "hl7engine/msh.hpp"

#include "hl7engine/message.hpp"

namespace hl7 {

std::optional<MshHeader> parse_msh(std::string_view message) {
  // Only the header line, so a large message isn't copied for ten fields. Some senders end lines
  // with \n instead of \r.
  const std::string_view line = message.substr(0, message.find_first_of("\r\n"));
  const auto parsed = Message::parse(std::string(line));

  // An ACK can't be built without MSH-2, MSH-9 and MSH-10. Message already checks MSH-2.
  if (!parsed || parsed->raw("MSH-9").empty() || parsed->raw("MSH-10").empty()) {
    return std::nullopt;
  }

  // raw, not get: the ACK sends these back exactly as they came.
  MshHeader header;
  header.field_separator = parsed->raw("MSH-1").front();
  header.encoding_characters = parsed->raw("MSH-2");
  header.sending_application = parsed->raw("MSH-3");
  header.sending_facility = parsed->raw("MSH-4");
  header.receiving_application = parsed->raw("MSH-5");
  header.receiving_facility = parsed->raw("MSH-6");
  header.message_type = parsed->raw("MSH-9");
  header.control_id = parsed->raw("MSH-10");
  header.processing_id = parsed->raw("MSH-11");
  header.version = parsed->raw("MSH-12");
  return header;
}

}  // namespace hl7
