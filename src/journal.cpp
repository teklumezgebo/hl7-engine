#include "hl7engine/journal.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <fstream>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>

#include "hl7engine/durable_sync.hpp"

namespace hl7 {

namespace {

using Json = nlohmann::ordered_json;  // keeps the fields in the order they are written below

int open_for_append(const std::filesystem::path& path) {
  // 0600: only the owner can read it, because messages hold patient data.
  const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
  if (fd == -1) {
    throw std::system_error(errno, std::generic_category(), "open journal");
  }
  return fd;
}

// write() may accept only part of the data, so keep going until all of it is written.
void write_all(int fd, std::string_view data) {
  while (!data.empty()) {
    const ssize_t written = ::write(fd, data.data(), data.size());
    if (written == -1) {
      if (errno == EINTR) {
        continue;  // interrupted by a signal before writing anything
      }
      throw std::system_error(errno, std::generic_category(), "write journal");
    }
    data.remove_prefix(static_cast<std::size_t>(written));
  }
}

bool is_utf8(std::string_view text) {
  try {
    static_cast<void>(Json(text).dump());  // throws if the text isn't valid UTF-8
    return true;
  } catch (const Json::type_error&) {
    return false;
  }
}

// Turns each byte into the character with that number, so any bytes can be stored in JSON.
std::string latin1_to_utf8(std::string_view bytes) {
  std::string text;
  for (const char c : bytes) {
    const unsigned int byte = static_cast<unsigned char>(c);
    if (byte < 0x80U) {
      text += c;
    } else {
      text += static_cast<char>(0xC0U | (byte >> 6U));
      text += static_cast<char>(0x80U | (byte & 0x3FU));
    }
  }
  return text;
}

// One record as a line of JSON, including the newline.
std::string to_line(std::uint64_t seq, const JournalEntry& entry) {
  Json record = {{"seq", seq},
                 {"received_at", entry.received_at},
                 {"peer", entry.peer},
                 {"control_id", entry.control_id},
                 {"message_type", entry.message_type},
                 {"raw", entry.raw}};
  if (!is_utf8(entry.raw)) {
    record["raw"] = latin1_to_utf8(entry.raw);
    record["raw_encoding"] = "latin1";
  }
  // replace: a bad byte in a lookup field becomes U+FFFD instead of stopping the save.
  return record.dump(-1, ' ', false, Json::error_handler_t::replace) + '\n';
}

// The record's sequence number, or nothing if the line isn't a complete record.
std::optional<std::uint64_t> seq_of(std::string_view line) {
  const Json record = Json::parse(line, nullptr, false);  // false: don't throw on bad JSON
  if (!record.is_object()) {
    return std::nullopt;
  }
  const auto seq = record.find("seq");
  if (seq == record.end() || !seq->is_number_unsigned()) {
    return std::nullopt;
  }
  return seq->get<std::uint64_t>();
}

// Repairs what a crash can leave at the end of the file. Returns the next sequence number.
std::uint64_t recover(const std::filesystem::path& path, int fd) {
  // ponytail: reads the whole file to find its last two lines. Read backwards from the end if
  // startup gets slow with a large journal.
  std::ifstream in(path, std::ios::binary);
  std::string text;
  std::string last;
  std::string previous;
  std::uintmax_t size = 0;
  std::uintmax_t last_start = 0;
  bool has_newline = true;
  while (std::getline(in, text)) {
    has_newline = !in.eof();
    last_start = size;
    size += text.size() + (has_newline ? 1 : 0);
    previous.swap(last);
    last.swap(text);
  }
  // A read error looks like the end of the file. Stop here, or good records could be cut off.
  if (size != std::filesystem::file_size(path)) {
    throw std::system_error(EIO, std::generic_category(), "read journal");
  }
  if (size == 0) {
    return 1;
  }

  if (const auto seq = seq_of(last)) {
    if (!has_newline) {
      write_all(fd, "\n");  // the crash cut off only the newline
    }
    return *seq + 1;
  }

  // The last line is torn. It was never ACKed, so the sender will send that message again.
  std::uint64_t next_seq = 1;
  if (last_start > 0) {
    const auto seq = seq_of(previous);
    if (!seq) {
      throw std::runtime_error("journal is damaged before its last line");
    }
    next_seq = *seq + 1;
  }
  if (::ftruncate(fd, static_cast<off_t>(last_start)) == -1) {
    throw std::system_error(errno, std::generic_category(), "truncate journal");
  }
  return next_seq;
}

// Syncing a file doesn't save its name in the folder, so a new file needs this too.
void sync_folder_of(const std::filesystem::path& path) {
  const auto folder = path.has_parent_path() ? path.parent_path() : std::filesystem::path(".");
  const UniqueFd fd(::open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  if (fd.get() == -1) {
    throw std::system_error(errno, std::generic_category(), "open journal folder");
  }
  durable_sync(fd.get());
}

}  // namespace

Journal::Journal(const std::filesystem::path& path)
    : fd_(open_for_append(path)), next_seq_(recover(path, fd_.get())) {
  sync_folder_of(path);
}

std::uint64_t Journal::append(const JournalEntry& entry) {
  const std::scoped_lock lock(mutex_);
  if (broken_) {
    throw std::system_error(EIO, std::generic_category(), "journal is broken, restart to repair");
  }
  const std::string line = to_line(next_seq_, entry);
  const off_t old_size = ::lseek(fd_.get(), 0, SEEK_END);
  if (old_size == -1) {
    throw std::system_error(errno, std::generic_category(), "find end of journal");
  }
  try {
    write_all(fd_.get(), line);
    durable_sync(fd_.get());
  } catch (...) {
    // Remove whatever was written, or the next record would be glued to a broken line.
    broken_ = ::ftruncate(fd_.get(), old_size) == -1;
    throw;
  }
  return next_seq_++;
}

}  // namespace hl7
