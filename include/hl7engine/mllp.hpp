#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace hl7 {

inline constexpr char kStartBlock = '\x0B';      // VT
inline constexpr char kEndBlock = '\x1C';        // FS
inline constexpr char kCarriageReturn = '\x0D';  // CR
inline constexpr std::size_t kDefaultMaxFrameBytes = std::size_t{1024} * 1024;

enum class FrameError : std::uint8_t {
  JunkBeforeStart,   // bytes arrived outside a frame (report once per run of junk)
  FrameTooLarge,     // frame exceeded max_frame_bytes and was dropped
  BadTerminator,     // 0x1C was not followed by 0x0D
  StartInsideFrame,  // 0x0B arrived before the current frame ended; partial frame dropped
};

struct FeedResult {
  std::vector<std::string> frames;  // complete messages, framing bytes removed
  std::vector<FrameError> errors;
};

// Turns a stream of TCP bytes into complete MLLP frames. Knows nothing about sockets,
// so it can be unit tested and fuzzed directly. State table: design doc section 6.2.
class FrameDecoder {
 public:
  explicit FrameDecoder(std::size_t max_frame_bytes = kDefaultMaxFrameBytes);

  // Feed the next chunk of bytes read from the socket. A chunk may end anywhere,
  // including in the middle of a frame or between 0x1C and 0x0D.
  [[nodiscard]] FeedResult feed(std::string_view bytes);

 private:
  enum class State : std::uint8_t { Idle, InFrame, SawFS };

  // Members, not locals in feed(): a frame may be split across reads.
  State state_ = State::Idle;
  std::string buffer_;          // message bytes of the frame in progress
  bool junk_reported_ = false;  // current run of junk already reported
  // TODO(M0 task 2): store max_frame_bytes and add Discarding for the size limit.
};

// Wraps a message in MLLP framing: 0x0B + message + 0x1C 0x0D.
[[nodiscard]] std::string frame(std::string_view message);

}  // namespace hl7
