// libFuzzer target: random bytes must never crash the decoder or the MSH parser.
// Build with the "fuzz" preset, then: ./build/fuzz/fuzz_frame_decoder -max_total_time=60

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "hl7engine/mllp.hpp"
#include "hl7engine/msh.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::string_view input(reinterpret_cast<const char*>(data), size);
  hl7::FrameDecoder decoder(4096);
  for (const auto& f : decoder.feed(input).frames) {
    (void)hl7::parse_msh(f);
  }
  (void)hl7::parse_msh(input);
  return 0;
}
