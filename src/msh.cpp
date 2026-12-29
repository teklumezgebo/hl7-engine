#include "hl7engine/msh.hpp"

#include <vector>

namespace hl7 {

namespace {

std::vector<std::string_view> split(std::string_view text, char separator) {
  std::vector<std::string_view> parts;
  std::size_t end = 0;
  while ((end = text.find(separator)) != std::string_view::npos) {
    parts.push_back(text.substr(0, end));
    text.remove_prefix(end + 1);
  }
  parts.push_back(text);
  return parts;
}

}  // namespace

std::optional<MshHeader> parse_msh(std::string_view message) {
  // HL7 ends lines with \r, but some senders use \n. Without stopping there too, patient data from
  // the next line could be taken for header fields, and those are logged.
  const std::string_view segment = message.substr(0, message.find_first_of("\r\n"));
  if (segment.size() < 4 || !segment.starts_with("MSH")) {
    return std::nullopt;
  }

  // MSH-1 is the separator itself, so parts[i] is MSH-(i+1).
  const char separator = segment[3];
  auto parts = split(segment, separator);
  if (parts.size() < 12) {
    parts.resize(12);  // fields missing from the end count as empty
  }

  // An ACK can't be built without MSH-2, MSH-9 and MSH-10.
  if (parts[1].empty() || parts[8].empty() || parts[9].empty()) {
    return std::nullopt;
  }

  MshHeader header;
  header.field_separator = separator;
  header.encoding_characters = parts[1];
  header.sending_application = parts[2];
  header.sending_facility = parts[3];
  header.receiving_application = parts[4];
  header.receiving_facility = parts[5];
  header.message_type = parts[8];
  header.control_id = parts[9];
  header.processing_id = parts[10];
  header.version = parts[11];
  return header;
}

}  // namespace hl7
