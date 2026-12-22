#include "hl7engine/journal.hpp"

#include <stdexcept>

namespace hl7 {

Journal::Journal(const std::filesystem::path& /*path*/) {
  // TODO(M0 task 5): open with O_WRONLY | O_CREAT | O_APPEND, run crash recovery.
}

std::uint64_t Journal::append(const JournalEntry& /*entry*/) {
  // TODO(M0 task 5): lock, serialize with nlohmann::json, write_all, durable_sync.
  throw std::logic_error("Journal::append is not implemented yet (M0 task 5)");
}

}  // namespace hl7
