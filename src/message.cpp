#include "hl7engine/message.hpp"

#include <utility>

namespace hl7 {

std::optional<Message> Message::parse(std::string text) {
  const std::string_view all = text;
  const std::string_view header = all.substr(0, all.find_first_of("\r\n"));
  if (header.size() < 5 || !header.starts_with("MSH")) {
    return std::nullopt;
  }

  // MSH-1 is the character after "MSH". MSH-2 runs from there to the next one like it.
  const char field_separator = header[3];
  const std::string_view encoding = header.substr(4, header.find(field_separator, 4) - 4);
  if (encoding.empty()) {
    return std::nullopt;
  }

  Message message;
  message.field_separator_ = field_separator;
  message.component_separator_ = encoding[0];
  if (encoding.size() > 1) {
    message.repetition_separator_ = encoding[1];
  }
  if (encoding.size() > 3) {
    message.subcomponent_separator_ = encoding[3];  // encoding[2] is the escape character
  }
  message.text_ = std::move(text);  // last, because the views above point into `text`
  return message;
}

}  // namespace hl7
