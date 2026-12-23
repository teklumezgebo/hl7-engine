#include "hl7engine/mllp.hpp"

#include <utility>

namespace hl7 {

FrameDecoder::FrameDecoder(std::size_t /*max_frame_bytes*/) {}

FeedResult FrameDecoder::feed(std::string_view bytes) {
  FeedResult result;
  for (const char c : bytes) {
    switch (state_) {
      case State::Idle:
        if (c == kStartBlock) {
          buffer_.clear();
          junk_reported_ = false;
          state_ = State::InFrame;
        } else if (!junk_reported_) {
          result.errors.push_back(FrameError::JunkBeforeStart);
          junk_reported_ = true;
        }
        break;
      case State::InFrame:
        // TODO(M0 task 2): handle kStartBlock (StartInsideFrame) and the size limit.
        if (c == kEndBlock) {
          state_ = State::SawFS;
        } else {
          buffer_ += c;
        }
        break;
      case State::SawFS:
        // TODO(M0 task 2): report BadTerminator when this is not kCarriageReturn.
        if (c == kCarriageReturn) {
          result.frames.push_back(std::move(buffer_));
        }
        state_ = State::Idle;
        break;
    }
  }
  return result;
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
