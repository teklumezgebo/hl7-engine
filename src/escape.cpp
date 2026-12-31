#include "hl7engine/escape.hpp"

#include <charconv>

namespace hl7 {

namespace {

// The separator a code stands for. `code` is what is between the two escape characters.
std::optional<char> decode_separator(std::string_view code, const Separators& separators) {
  if (code.size() != 1) {
    return std::nullopt;
  }
  switch (code[0]) {
    case 'F':
      return separators.field;
    case 'S':
      return separators.component;
    case 'T':
      return separators.subcomponent;
    case 'R':
      return separators.repetition;
    case 'E':
      return separators.escape;
    default:
      return std::nullopt;
  }
}

// The bytes in a hex code such as X0D0A, where every two digits are one byte.
std::optional<std::string> decode_hex(std::string_view code) {
  if (!code.starts_with('X') || code.size() < 3 || code.size() % 2 == 0) {
    return std::nullopt;
  }
  std::string bytes;
  for (std::size_t i = 1; i < code.size(); i += 2) {
    const std::string_view digits = code.substr(i, 2);
    unsigned char byte = 0;
    const auto result = std::from_chars(digits.data(), digits.data() + digits.size(), byte, 16);
    if (result.ptr != digits.data() + digits.size()) {
      return std::nullopt;  // it stopped early, so one of them isn't a hex digit
    }
    bytes += static_cast<char>(byte);
  }
  return bytes;
}

}  // namespace

std::string unescape(std::string_view value, const Separators& separators) {
  std::string decoded;
  while (separators.escape) {
    const std::size_t start = value.find(*separators.escape);
    if (start == std::string_view::npos) {
      break;
    }
    const std::size_t end = value.find(*separators.escape, start + 1);
    if (end == std::string_view::npos) {
      break;  // unfinished
    }

    decoded += value.substr(0, start);
    const std::string_view code = value.substr(start + 1, end - start - 1);
    if (const auto separator = decode_separator(code, separators)) {
      decoded += *separator;
    } else if (const auto bytes = decode_hex(code)) {
      decoded += *bytes;
    } else {
      decoded += value.substr(start, end - start + 1);  // not a code we know, so keep it
    }
    value.remove_prefix(end + 1);
  }
  decoded += value;
  return decoded;
}

}  // namespace hl7
