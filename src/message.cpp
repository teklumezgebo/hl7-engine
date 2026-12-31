#include "hl7engine/message.hpp"

#include <algorithm>
#include <utility>

namespace hl7 {

namespace {

bool is_capital(char c) { return c >= 'A' && c <= 'Z'; }
bool is_capital_or_digit(char c) { return is_capital(c) || (c >= '0' && c <= '9'); }

// Whether `text` starts with a segment name, such as PID or PV1.
bool starts_with_name(std::string_view text) {
  return text.size() >= 3 && is_capital(text[0]) && is_capital_or_digit(text[1]) &&
         is_capital_or_digit(text[2]);
}

}  // namespace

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
  message.find_segments();
  return message;
}

void Message::find_segments() {
  const std::string_view all = text_;
  std::size_t line_number = 0;
  std::size_t start = 0;
  while (start < all.size()) {
    ++line_number;
    const std::size_t end = std::min(all.find_first_of("\r\n", start), all.size());
    const std::string_view line = all.substr(start, end - start);
    if (starts_with_name(line) && (line.size() == 3 || line[3] == field_separator_)) {
      segments_.push_back({start, line.size()});
    } else if (!line.empty()) {
      bad_lines_.push_back(line_number);
    }
    start = end + (all.substr(end, 2) == "\r\n" ? 2 : 1);
  }
}

const std::vector<std::size_t>& Message::bad_lines() const { return bad_lines_; }

}  // namespace hl7
