#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "hl7engine/msh.hpp"

namespace hl7 {

enum class AckCode : std::uint8_t {
  Accept,  // MSA|AA
  Error,   // MSA|AE
  Reject,  // MSA|AR
};

// Builds the ACK reply from design doc section 5.3 (without MLLP framing).
// - sender/receiver fields are swapped relative to `original`
// - MSA-2 echoes original.control_id
// - `ack_control_id` is the new MSH-10 for the ACK itself
// - `timestamp` is MSH-7, formatted YYYYMMDDHHMMSS
// To reject an unparseable message, pass a default-constructed MshHeader.
[[nodiscard]] std::string build_ack(const MshHeader& original, AckCode code,
                                    std::string_view ack_control_id, std::string_view timestamp);

}  // namespace hl7
