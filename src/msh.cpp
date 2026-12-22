#include "hl7engine/msh.hpp"

namespace hl7 {

std::optional<MshHeader> parse_msh(std::string_view /*message*/) {
  // TODO(M0 task 3): parse MSH-1..MSH-12. Write the tests first.
  return std::nullopt;
}

}  // namespace hl7
