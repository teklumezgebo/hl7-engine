#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace hl7 {

// The MSH fields needed to build an ACK. Defaults are the standard delimiters,
// so a default-constructed header can be used to reject an unparseable message.
struct MshHeader {
  char field_separator = '|';                 // MSH-1
  std::string encoding_characters = "^~\\&";  // MSH-2
  std::string sending_application;            // MSH-3
  std::string sending_facility;               // MSH-4
  std::string receiving_application;          // MSH-5
  std::string receiving_facility;             // MSH-6
  std::string message_type;                   // MSH-9, e.g. "ADT^A01^ADT_A01"
  std::string control_id;                     // MSH-10
  std::string processing_id;                  // MSH-11
  std::string version;                        // MSH-12
};

// Parses the first segment of `message`. Returns nullopt if it is not a usable MSH
// segment. Read delimiters from the message itself; never assume "|^~\&".
// Remember the numbering trap: MSH-1 IS the field separator (design doc 5.2).
[[nodiscard]] std::optional<MshHeader> parse_msh(std::string_view message);

}  // namespace hl7
