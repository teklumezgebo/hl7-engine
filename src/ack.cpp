#include "hl7engine/ack.hpp"

namespace hl7 {

std::string build_ack(const MshHeader& /*original*/, AckCode /*code*/,
                      std::string_view /*ack_control_id*/, std::string_view /*timestamp*/) {
  // TODO(M0 task 4): build MSH + MSA segments, each ending in '\r'.
  return {};
}

}  // namespace hl7
