#pragma once

#include <cstdint>
#include <filesystem>
#include <string_view>

namespace hl7 {

struct JournalEntry {
  std::string_view received_at;   // ISO 8601 UTC, e.g. "2026-12-20T10:30:00.123Z"
  std::string_view peer;          // "ip:port" of the sender
  std::string_view control_id;    // MSH-10
  std::string_view message_type;  // MSH-9
  std::string_view raw;           // exact bytes received, never modified
};

// Append-only JSON Lines file of every accepted message (design doc section 6.4).
class Journal {
 public:
  // Opens or creates the file. Recovers from a crash: truncates a torn final line
  // and continues the sequence number from the last good record.
  explicit Journal(const std::filesystem::path& path);

  Journal(const Journal&) = delete;
  Journal& operator=(const Journal&) = delete;
  Journal(Journal&&) = delete;
  Journal& operator=(Journal&&) = delete;

  // Appends one record and makes it durable (durable_sync) before returning.
  // Thread-safe. Returns the record's sequence number.
  // Throws std::system_error if the write or sync fails: the caller must NOT ack.
  std::uint64_t append(const JournalEntry& entry);

 private:
  // TODO(M0 task 5): mutex, file descriptor, next sequence number.
  // Hold the fd in an RAII UniqueFd so no destructor is needed here (rule of zero).
};

}  // namespace hl7
