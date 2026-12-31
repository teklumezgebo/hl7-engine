#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace hl7 {

// The characters a message uses to separate its parts. One that is empty isn't declared by the
// message, so it means nothing special there.
struct Separators {
  char field = '|';
  std::optional<char> component;
  std::optional<char> repetition;
  std::optional<char> escape;
  std::optional<char> subcomponent;
};

// Decodes the escape sequences in one value, so "Smith \T\ Sons" gives "Smith & Sons".
// Cut the value out of the message first: a decoded separator is ordinary text.
// Codes that are unknown, broken or unfinished stay as they are (design doc M1 6.5).
[[nodiscard]] std::string unescape(std::string_view value, const Separators& separators);

}  // namespace hl7
