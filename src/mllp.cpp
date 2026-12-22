#include "hl7engine/mllp.hpp"

namespace hl7 {

FrameDecoder::FrameDecoder(std::size_t /*max_frame_bytes*/) {}

FeedResult FrameDecoder::feed(std::string_view /*bytes*/) {
  // TODO(M0 task 2): implement the state table from design doc section 6.2.
  return {};
}

std::string frame(std::string_view message) {
  std::string out;
  out.reserve(message.size() + 3);
  out += kStartBlock;
  out += message;
  out += kEndBlock;
  out += kCarriageReturn;
  return out;
}

}  // namespace hl7
