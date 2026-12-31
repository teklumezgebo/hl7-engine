#include "hl7engine/message.hpp"

#include <algorithm>
#include <charconv>
#include <stdexcept>
#include <system_error>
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

// A path such as OBX[3]-5[2].1.2, taken apart. 0 means the number was left out.
struct Path {
  std::string_view segment;
  std::size_t segment_index = 0;
  std::size_t field = 0;
  std::size_t repetition = 0;
  std::size_t component = 0;
  std::size_t subcomponent = 0;
};

// `rest` is the part of the path from the mistake on.
[[noreturn]] void refuse_path(std::string_view rest) {
  throw std::invalid_argument("invalid HL7 path at \"" + std::string(rest) + "\"");
}

// The take_ functions read from the front of `rest` and remove what they read.
bool take(std::string_view& rest, char expected) {
  if (!rest.starts_with(expected)) {
    return false;
  }
  rest.remove_prefix(1);
  return true;
}

std::size_t take_number(std::string_view& rest) {
  std::size_t number = 0;
  const auto [end, error] = std::from_chars(rest.data(), rest.data() + rest.size(), number);
  if (error != std::errc() || number == 0) {
    refuse_path(rest);
  }
  rest.remove_prefix(static_cast<std::size_t>(end - rest.data()));
  return number;
}

// "[2]" gives 2. No bracket gives 0.
std::size_t take_index(std::string_view& rest) {
  if (!take(rest, '[')) {
    return 0;
  }
  const std::size_t number = take_number(rest);
  if (!take(rest, ']')) {
    refuse_path(rest);
  }
  return number;
}

Path parse_path(std::string_view rest) {
  if (!starts_with_name(rest)) {
    refuse_path(rest);
  }
  Path path;
  path.segment = rest.substr(0, 3);
  rest.remove_prefix(3);
  path.segment_index = take_index(rest);
  if (take(rest, '-')) {
    path.field = take_number(rest);
    path.repetition = take_index(rest);
    if (take(rest, '.')) {
      path.component = take_number(rest);
      if (take(rest, '.')) {
        path.subcomponent = take_number(rest);
      }
    }
  }
  if (!rest.empty()) {
    refuse_path(rest);
  }
  return path;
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
