// Tests for Journal (issue #4, M0 task 5). File format and recovery rules: design doc section 6.4.
// To work through them one at a time while implementing:
//   ctest --preset dev -R JournalTest.StartsAtOneAndCountsUp

#include "hl7engine/journal.hpp"

#include <fcntl.h>
#include <gtest/gtest.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "hl7engine/durable_sync.hpp"

using hl7::Journal;
using hl7::JournalEntry;
using nlohmann::json;

namespace {

// What the stand-in durable_sync below does. Reset before every test.
std::atomic<int> sync_calls = 0;
std::atomic<ino_t> synced_folder = 0;  // which folder was last synced, 0 if none
std::atomic<int> synced_fd = -1;       // the last thing synced
std::function<void()> on_sync;

}  // namespace

// Replaces the real durable_sync in this test program: the linker uses this one and never pulls
// the library's copy in. Tests can then see when a sync happens and make it fail.
void hl7::durable_sync(int fd) {
  ++sync_calls;
  synced_fd = fd;
  struct stat info = {};
  if (::fstat(fd, &info) == 0 && S_ISDIR(info.st_mode)) {
    synced_folder = info.st_ino;
  }
  if (on_sync) {
    on_sync();
  }
}

namespace {

constexpr std::string_view kRaw =
    "MSH|^~\\&|REGSYS|HOSP|EHR|HOSP|20261220103000||ADT^A01|MSG1|P|2.5.1\r";

// Records written by hand in the design doc's format, so recovery is tested without append().
constexpr std::string_view kRecord1 =
    R"({"seq":1,"received_at":"2026-12-20T10:30:00.123Z","peer":"127.0.0.1:53122",)"
    R"("control_id":"MSG1","message_type":"ADT^A01","raw":"MSH|^~\\&|A\r"})";
constexpr std::string_view kRecord2 =
    R"({"seq":2,"received_at":"2026-12-20T10:30:01.456Z","peer":"127.0.0.1:53122",)"
    R"("control_id":"MSG2","message_type":"ADT^A08","raw":"MSH|^~\\&|B\r"})";

JournalEntry entry(std::string_view control_id = "MSG1", std::string_view raw = kRaw) {
  return {.received_at = "2026-12-20T10:30:00.123Z",
          .peer = "127.0.0.1:53122",
          .control_id = control_id,
          .message_type = "ADT^A01",
          .raw = raw};
}

// While this exists, no file can grow past `bytes`: a write stops partway, then fails.
// It behaves like a full disk, and works the same on Linux and macOS.
class FileSizeLimit {
 public:
  explicit FileSizeLimit(std::uintmax_t bytes) : old_handler_(std::signal(SIGXFSZ, SIG_IGN)) {
    ::getrlimit(RLIMIT_FSIZE, &old_limit_);
    rlimit limit = old_limit_;
    limit.rlim_cur = static_cast<rlim_t>(bytes);
    ::setrlimit(RLIMIT_FSIZE, &limit);
  }
  ~FileSizeLimit() {
    ::setrlimit(RLIMIT_FSIZE, &old_limit_);
    std::signal(SIGXFSZ, old_handler_);
  }
  FileSizeLimit(const FileSizeLimit&) = delete;
  FileSizeLimit& operator=(const FileSizeLimit&) = delete;

 private:
  void (*old_handler_)(int);
  rlimit old_limit_{};
};

// Gives every test its own empty folder, deleted afterwards.
class JournalTest : public testing::Test {
 protected:
  void SetUp() override {
    sync_calls = 0;
    synced_folder = 0;
    on_sync = nullptr;
    std::string pattern = testing::TempDir() + "/hl7_journal_XXXXXX";
    ASSERT_NE(::mkdtemp(pattern.data()), nullptr);
    dir_ = pattern;
    path_ = dir_ / "journal.jsonl";
  }
  void TearDown() override {
    on_sync = nullptr;
    if (!dir_.empty()) {
      std::filesystem::remove_all(dir_);
    }
  }

  void write_file(std::string_view text) const {
    std::ofstream(path_, std::ios::binary | std::ios::trunc) << text;
  }
  [[nodiscard]] std::string read_file() const {
    std::ifstream in(path_, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
  }
  // Every line parsed. A line that is unfinished or isn't JSON fails the test.
  [[nodiscard]] std::vector<json> records() const {
    std::vector<json> result;
    std::string text = read_file();
    while (!text.empty()) {
      const std::size_t end = text.find('\n');
      if (end == std::string::npos) {
        ADD_FAILURE() << "last line has no newline: " << text;
        break;
      }
      json record = json::parse(text.substr(0, end), nullptr, false);
      if (record.is_object()) {
        result.push_back(std::move(record));
      } else {
        ADD_FAILURE() << "not a JSON record: " << text.substr(0, end);
      }
      text.erase(0, end + 1);
    }
    return result;
  }

  std::filesystem::path dir_;
  std::filesystem::path path_;
};

std::string line(std::string_view record) { return std::string(record) + '\n'; }

}  // namespace

// ---------- writing records ----------

TEST_F(JournalTest, StartsAtOneAndCountsUp) {
  Journal journal(path_);
  EXPECT_EQ(journal.append(entry()), 1U);
  EXPECT_EQ(journal.append(entry()), 2U);
  EXPECT_EQ(journal.append(entry()), 3U);

  const auto saved = records();
  ASSERT_EQ(saved.size(), 3U);
  EXPECT_EQ(saved[0].at("seq"), 1);
  EXPECT_EQ(saved[1].at("seq"), 2);
  EXPECT_EQ(saved[2].at("seq"), 3);
}

TEST_F(JournalTest, RecordHasAllSixFields) {
  Journal journal(path_);
  journal.append({.received_at = "2026-12-20T10:30:00.123Z",
                  .peer = "10.0.0.7:4000",
                  .control_id = "CTRL-9",
                  .message_type = "ORU^R01^ORU_R01",
                  .raw = "MSH|the message"});

  const auto saved = records();
  ASSERT_EQ(saved.size(), 1U);
  EXPECT_EQ(saved[0], (json{{"seq", 1},
                            {"received_at", "2026-12-20T10:30:00.123Z"},
                            {"peer", "10.0.0.7:4000"},
                            {"control_id", "CTRL-9"},
                            {"message_type", "ORU^R01^ORU_R01"},
                            {"raw", "MSH|the message"}}));
}

TEST_F(JournalTest, RawRoundTripsByteForByte) {
  std::string every_ascii_byte;
  for (int c = 0; c < 128; ++c) {
    every_ascii_byte += static_cast<char>(c);
  }
  const std::vector<std::string> messages = {
      std::string(kRaw) + "PID|1||\"quoted\"|back\\slash\r",
      "line one\nline two\r\n",  // must still be a single line in the file
      every_ascii_byte,
      "Jos\xC3\xA9 \xE6\xBC\xA2 \xF0\x9F\x98\x80",  // UTF-8: 2, 3 and 4 byte characters
      "",
  };
  Journal journal(path_);
  for (const auto& message : messages) {
    journal.append(entry("MSG1", message));
  }

  const auto saved = records();
  ASSERT_EQ(saved.size(), messages.size());
  for (std::size_t i = 0; i < messages.size(); ++i) {
    EXPECT_EQ(saved[i].at("raw").get<std::string>(), messages[i]);
  }
}

// Decided: JSON can only hold UTF-8, so other messages are stored one character per byte
// (Latin-1), with a seventh field that says so. RecordHasAllSixFields checks that normal
// messages don't get the marker.
TEST_F(JournalTest, RawThatIsNotUtf8IsKeptWithAMarker) {
  std::string every_byte;
  std::string expected;  // the same bytes, each written as one UTF-8 character
  for (unsigned int c = 0; c < 256; ++c) {
    every_byte += static_cast<char>(c);
    if (c < 0x80) {
      expected += static_cast<char>(c);
    } else {
      expected += static_cast<char>(0xC0 | (c >> 6));
      expected += static_cast<char>(0x80 | (c & 0x3F));
    }
  }
  Journal journal(path_);
  journal.append(entry("MSG1", "Jos\xE9"));  // "José" as older systems send it
  journal.append(entry("MSG2", every_byte));

  const auto saved = records();
  ASSERT_EQ(saved.size(), 2U);
  EXPECT_EQ(saved[0].at("raw").get<std::string>(), "Jos\xC3\xA9");
  EXPECT_EQ(saved[0].at("raw_encoding"), "latin1");
  EXPECT_EQ(saved[1].at("raw").get<std::string>(), expected);
  EXPECT_EQ(saved[1].at("raw_encoding"), "latin1");
}

// The other fields are only for looking things up, and `raw` has the exact bytes. So an odd
// character in one of them must not stop the message from being saved.
TEST_F(JournalTest, OtherFieldsThatAreNotUtf8DoNotStopTheSave) {
  Journal journal(path_);
  JournalEntry odd = entry("ID\xE9", "MSH|ID\xE9");
  odd.message_type = "ADT\xE9";
  EXPECT_EQ(journal.append(odd), 1U);

  const auto saved = records();
  ASSERT_EQ(saved.size(), 1U);
  EXPECT_TRUE(saved[0].at("control_id").get<std::string>().starts_with("ID"));
  EXPECT_TRUE(saved[0].at("message_type").get<std::string>().starts_with("ADT"));
  EXPECT_EQ(saved[0].at("raw").get<std::string>(), "MSH|ID\xC3\xA9");
}

// ---------- opening a journal ----------

TEST_F(JournalTest, CreatesTheFileReadableOnlyByItsOwner) {
  const Journal journal(path_);
  struct stat info = {};
  ASSERT_EQ(::stat(path_.c_str(), &info), 0);
  EXPECT_EQ(info.st_mode & 0777, 0600U);
}

// Syncing a file doesn't save its name in the folder. Without this, a power cut soon after the
// journal is created could lose the whole file.
TEST_F(JournalTest, OpeningSyncsTheFolder) {
  struct stat folder = {};
  ASSERT_EQ(::stat(dir_.c_str(), &folder), 0);
  const Journal journal(path_);
  EXPECT_EQ(synced_folder, folder.st_ino);
}

TEST_F(JournalTest, OpeningSyncsTheFolderForABareFileName) {
  struct stat folder = {};
  ASSERT_EQ(::stat(dir_.c_str(), &folder), 0);
  const auto old_folder = std::filesystem::current_path();
  std::filesystem::current_path(dir_);
  EXPECT_NO_THROW(Journal("journal.jsonl"));
  std::filesystem::current_path(old_folder);
  EXPECT_EQ(synced_folder, folder.st_ino);
}

TEST_F(JournalTest, EmptyFileStartsAtOne) {
  write_file("");
  Journal journal(path_);
  EXPECT_EQ(journal.append(entry()), 1U);
  EXPECT_EQ(records().size(), 1U);
}

TEST_F(JournalTest, ReopeningContinuesTheSequence) {
  {
    Journal journal(path_);
    journal.append(entry("MSG1"));
    journal.append(entry("MSG2"));
  }
  const std::string before = read_file();
  Journal journal(path_);
  EXPECT_EQ(read_file(), before);  // opening a healthy journal changes nothing
  EXPECT_EQ(journal.append(entry("MSG3")), 3U);
  EXPECT_TRUE(read_file().starts_with(before));
  EXPECT_EQ(records().size(), 3U);
}

// The next number comes from the last record, not from counting lines.
TEST_F(JournalTest, ContinuesFromTheLastRecordNotTheLineCount) {
  write_file(
      R"({"seq":41,"received_at":"t","peer":"p","control_id":"c","message_type":"m","raw":"r"})"
      "\n");
  Journal journal(path_);
  EXPECT_EQ(journal.append(entry()), 42U);
}

// Catches recovery that only looks at a fixed-size piece from the end of the file.
TEST_F(JournalTest, ReopensAfterAVeryLongRecord) {
  const std::string big(1024 * 1024, 'x');  // the largest message the decoder allows
  {
    Journal journal(path_);
    journal.append(entry("SMALL"));
    journal.append(entry("BIG", big));
  }
  Journal journal(path_);
  EXPECT_EQ(journal.append(entry()), 3U);
  const auto saved = records();
  ASSERT_EQ(saved.size(), 3U);
  EXPECT_EQ(saved[1].at("raw").get<std::string>(), big);
}

TEST_F(JournalTest, ThrowsIfTheFileCannotBeOpened) {
  EXPECT_THROW(Journal(dir_ / "no-such-folder" / "journal.jsonl"), std::system_error);
}

// ---------- recovering from a crash ----------

// A crash can stop a write after any byte, so try them all.
TEST_F(JournalTest, TornLastLineIsRemovedWhereverItWasCut) {
  for (std::size_t cut = 1; cut < kRecord2.size(); ++cut) {
    SCOPED_TRACE(cut);
    write_file(line(kRecord1) + std::string(kRecord2.substr(0, cut)));
    const Journal journal(path_);
    ASSERT_EQ(read_file(), line(kRecord1));
  }
}

TEST_F(JournalTest, AppendsCleanlyAfterRemovingATornLine) {
  write_file(line(kRecord1) + R"({"seq":2,"received_at":"2026-)");
  Journal journal(path_);
  EXPECT_EQ(journal.append(entry("NEW")), 2U);
  const auto saved = records();
  ASSERT_EQ(saved.size(), 2U);
  EXPECT_EQ(saved[0], json::parse(kRecord1));
  EXPECT_EQ(saved[1].at("control_id"), "NEW");
}

TEST_F(JournalTest, TornOnlyLineLeavesAnEmptyJournal) {
  write_file(R"({"seq":1,"rec)");
  Journal journal(path_);
  EXPECT_EQ(read_file(), "");
  EXPECT_EQ(journal.append(entry()), 1U);
}

// The line is finished, but what is on it is not a record.
TEST_F(JournalTest, InvalidLastLineWithNewlineIsRemoved) {
  write_file(line(kRecord1) + "{\"seq\":2,\"rec\n");
  Journal journal(path_);
  EXPECT_EQ(read_file(), line(kRecord1));
  EXPECT_EQ(journal.append(entry()), 2U);
}

// Decided: the record is complete, so it is kept, and the next one starts on its own line.
TEST_F(JournalTest, CompleteLastLineWithoutNewlineIsKept) {
  write_file(line(kRecord1) + std::string(kRecord2));
  Journal journal(path_);
  EXPECT_EQ(journal.append(entry("NEW")), 3U);
  const auto saved = records();
  ASSERT_EQ(saved.size(), 3U);
  EXPECT_EQ(saved[1], json::parse(kRecord2));
  EXPECT_EQ(saved[2].at("control_id"), "NEW");
}

// A crash can only damage the last line. Anything more needs a person to look at it, so the
// journal refuses to open and leaves the file alone.
TEST_F(JournalTest, DamageBeforeTheLastLineIsNotDeleted) {
  const std::string damaged = line(kRecord1) + "damaged\n" + R"({"seq":3,"rec)";
  write_file(damaged);
  EXPECT_THROW(Journal{path_}, std::runtime_error);
  EXPECT_EQ(read_file(), damaged);
}

// If the old records can't be read, starting again at 1 would reuse their numbers.
TEST_F(JournalTest, ThrowsIfTheOldRecordsCannotBeRead) {
  if (::geteuid() == 0) {
    GTEST_SKIP() << "root can read everything";
  }
  write_file(line(kRecord1));
  std::filesystem::permissions(path_, std::filesystem::perms::owner_write);
  EXPECT_THROW(Journal{path_}, std::system_error);
  std::filesystem::permissions(path_, std::filesystem::perms::owner_all);
  EXPECT_EQ(read_file(), line(kRecord1));
}

// ---------- safely on disk before returning ----------

TEST_F(JournalTest, SyncsTheWholeRecordBeforeReturning) {
  Journal journal(path_);
  for (int i = 0; i < 2; ++i) {
    std::string at_sync;
    on_sync = [&] { at_sync = read_file(); };
    sync_calls = 0;
    journal.append(entry());
    EXPECT_GE(sync_calls, 1);
    EXPECT_EQ(at_sync, read_file());  // nothing was written after the sync
    EXPECT_FALSE(at_sync.empty());
  }
}

// Decided: a failed append leaves the file as it was. Otherwise the next record would be glued to
// the broken line, and recovery would later delete a message that had already been accepted.
TEST_F(JournalTest, FailedWriteThrowsAndLeavesNoTrace) {
  Journal journal(path_);
  journal.append(entry("MSG1"));
  const std::string before = read_file();
  {
    const FileSizeLimit disk_full(before.size() + 20);  // room for only part of a record
    EXPECT_THROW(journal.append(entry("LOST")), std::system_error);
  }
  EXPECT_EQ(read_file(), before);

  EXPECT_EQ(journal.append(entry("MSG2")), 2U);
  const auto saved = records();
  ASSERT_EQ(saved.size(), 2U);
  EXPECT_EQ(saved[1].at("control_id"), "MSG2");
}

TEST_F(JournalTest, FailedSyncThrowsAndLeavesNoTrace) {
  Journal journal(path_);
  journal.append(entry("MSG1"));
  const std::string before = read_file();
  on_sync = [] { throw std::system_error(EIO, std::generic_category(), "test"); };
  EXPECT_THROW(journal.append(entry("LOST")), std::system_error);
  on_sync = nullptr;
  EXPECT_EQ(read_file(), before);

  EXPECT_EQ(journal.append(entry("MSG2")), 2U);
  EXPECT_EQ(records().size(), 2U);
}

// If the broken line can't be removed, a later record would be glued to it. So nothing more is
// saved until a restart, when recovery cleans up.
TEST_F(JournalTest, RefusesToSaveAfterAFailedRepair) {
  Journal journal(path_);
  journal.append(entry("MSG1"));

  // Swap the journal's file for a read-only one, so removing the failed record fails too.
  int real_file = -1;
  on_sync = [&] {
    real_file = ::dup(synced_fd);
    const int read_only = ::open("/dev/null", O_RDONLY);
    ::dup2(read_only, synced_fd);
    ::close(read_only);
    throw std::system_error(EIO, std::generic_category(), "test");
  };
  EXPECT_THROW(journal.append(entry("LOST")), std::system_error);
  on_sync = nullptr;
  ::dup2(real_file, synced_fd);  // the file works again, but the failed record is still in it
  ::close(real_file);

  const std::string before = read_file();
  EXPECT_THROW(journal.append(entry("MSG2")), std::system_error);
  EXPECT_EQ(read_file(), before);
}

// ---------- many threads ----------

TEST_F(JournalTest, ConcurrentAppendsDoNotMix) {
  constexpr std::size_t kThreads = 8;
  constexpr std::size_t kEach = 25;
  // A slow sync makes the threads overlap, so a missing lock shows up every time.
  on_sync = [] { std::this_thread::sleep_for(std::chrono::microseconds(200)); };

  Journal journal(path_);
  std::vector<std::vector<std::uint64_t>> returned(kThreads);
  std::vector<std::thread> threads;
  for (std::size_t t = 0; t < kThreads; ++t) {
    threads.emplace_back([&, t] {
      const std::string raw(1000 * (t + 1), static_cast<char>('a' + t));
      try {
        for (std::size_t i = 0; i < kEach; ++i) {
          const std::string id = std::to_string(t) + "-" + std::to_string(i);
          returned[t].push_back(journal.append(entry(id, raw)));
        }
      } catch (const std::exception& error) {
        ADD_FAILURE() << error.what();  // an exception leaving a thread would end the program
      }
    });
  }
  for (auto& thread : threads) {
    thread.join();
  }

  const auto saved = records();
  ASSERT_EQ(saved.size(), kThreads * kEach);
  for (std::size_t i = 0; i < saved.size(); ++i) {
    EXPECT_EQ(saved[i].at("seq"), i + 1);  // unique, no gaps, and in file order
  }
  // Each caller got the number of its own record, and that record is intact.
  for (std::size_t t = 0; t < kThreads; ++t) {
    ASSERT_EQ(returned[t].size(), kEach);
    for (std::size_t i = 0; i < kEach; ++i) {
      const std::uint64_t seq = returned[t][i];
      ASSERT_TRUE(seq >= 1 && seq <= saved.size());
      const json& record = saved[seq - 1];
      EXPECT_EQ(record.at("control_id"), std::to_string(t) + "-" + std::to_string(i));
      EXPECT_EQ(record.at("raw").get<std::string>(),
                std::string(1000 * (t + 1), static_cast<char>('a' + t)));
    }
  }
}
