#include "hl7engine/mllp.hpp"

#include <utility>

namespace hl7 {

FrameDecoder::FrameDecoder(std::size_t max_frame_bytes) : max_frame_bytes_(max_frame_bytes) {}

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
        if (c == kStartBlock) {  // sender restarted: drop the partial, start fresh
          result.errors.push_back(FrameError::StartInsideFrame);
          buffer_.clear();
        } else if (c == kEndBlock) {
          state_ = State::SawFS;
        } else if (buffer_.size() >= max_frame_bytes_) {
          result.errors.push_back(FrameError::FrameTooLarge);
          state_ = State::Discarding;
        } else {
          buffer_ += c;
        }
        break;
      case State::SawFS:
        if (c == kCarriageReturn) {
          result.frames.push_back(std::move(buffer_));
          state_ = State::Idle;
        } else {
          result.errors.push_back(FrameError::BadTerminator);
          if (c == kStartBlock) {  // still starts the next frame, so don't lose it
            buffer_.clear();
            state_ = State::InFrame;
          } else {
            state_ = State::Idle;
          }
        }
        break;
      case State::Discarding:  // rest of an oversized frame: already reported, not junk
        if (c == kStartBlock) {
          buffer_.clear();
          state_ = State::InFrame;
        }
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
