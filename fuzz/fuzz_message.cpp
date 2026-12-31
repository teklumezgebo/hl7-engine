// libFuzzer target: no input may crash the message parser, or make it disagree with itself.
// Build with the "fuzz" preset, then:
//   mkdir -p build/fuzz/corpus_message
//   ./build/fuzz/fuzz_message build/fuzz/corpus_message fuzz/messages -max_total_time=300

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>

#include "hl7engine/message.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const auto message = hl7::Message::parse(std::string(reinterpret_cast<const char*>(data), size));
  if (!message) {
    return 0;
  }
  // Every value must be found again under its own path.
  for (const hl7::Value& value : message->values()) {
    if (message->get(value.path) != value.text) {
      std::abort();
    }
  }
  return 0;
}
