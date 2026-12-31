// hl7-print: prints every value in an HL7 message (design doc M1 6.7).
// It shows message contents on purpose, so use it with synthetic data only.

#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>

#include "hl7engine/message.hpp"

namespace {

// Shows control characters as hex codes, such as \X0D\. A value then stays on one line and can't
// send commands to the terminal.
std::string printable(std::string_view text) {
  constexpr std::string_view kDigits = "0123456789ABCDEF";
  std::string shown;
  for (const char c : text) {
    const auto byte = static_cast<unsigned char>(c);
    if (byte < 0x20 || byte == 0x7F) {
      shown += {'\\', 'X', kDigits[byte / 16], kDigits[byte % 16], '\\'};
    } else {
      shown += c;
    }
  }
  return shown;
}

int print(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file || std::filesystem::is_directory(path)) {  // a folder can be opened, but not read
    std::cerr << "hl7-print: can't read " << path << '\n';
    return 1;
  }
  const auto message = hl7::Message::parse({std::istreambuf_iterator<char>(file), {}});
  if (!message) {
    std::cerr << "hl7-print: " << path
              << " is not an HL7 message: it needs a usable MSH line first\n";
    return 1;
  }

  for (const hl7::Value& value : message->values()) {
    std::cout << std::left << std::setw(11) << value.path << ' ' << printable(value.text) << '\n';
  }
  for (const std::size_t line : message->bad_lines()) {
    std::cerr << "line " << line << " is not a segment\n";
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  try {
    if (argc != 2) {
      std::cerr << "usage: hl7-print FILE\n";
      return 2;
    }
    return print(argv[1]);
  } catch (const std::exception& error) {
    std::fprintf(stderr, "hl7-print: %s\n", error.what());
    return 1;
  }
}
