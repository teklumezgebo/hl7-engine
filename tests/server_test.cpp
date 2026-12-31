// Tests for the TCP server (issue #1, M0 task 6), plus the end-to-end part of issue #5 and the
// bad input and logging tests of issue #6.
// Each test starts the real hl7-engine program and talks to it over TCP. Design doc: section 6.
// To work through them one at a time while implementing:
//   ctest --preset dev -R ServerTest.AcceptsAMessage

#include <arpa/inet.h>
#include <fcntl.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <optional>
#include <random>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "hl7engine/mllp.hpp"

using nlohmann::json;

namespace {

constexpr auto kTimeout = std::chrono::seconds(10);
constexpr rlim_t kNoLimit = 0;

std::string message(const std::string& control_id, const std::string& note = "") {
  std::string text = "MSH|^~\\&|REGSYS|HOSP|EHR|HOSP|20261226103000||ADT^A01|" + control_id +
                     "|P|2.5.1\rPID|1||1001||Silva^Ana\r";
  return note.empty() ? text : text + "NTE|1||" + note + "\r";
}

std::string read_file(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}

sockaddr_in address(const std::string& ip, std::uint16_t port) {
  sockaddr_in result = {};
  result.sin_family = AF_INET;
  result.sin_port = htons(port);
  ::inet_pton(AF_INET, ip.c_str(), &result.sin_addr);
  return result;
}

// One running copy of hl7-engine. Its log goes to a file.
class Server {
 public:
  // max_file_bytes: no file the server writes can grow past this, like a full disk.
  Server(const std::filesystem::path& folder, std::vector<std::string> args,
         rlim_t max_file_bytes = kNoLimit)
      : log_path_(folder / "server.log") {
    args.insert(args.begin(), HL7_ENGINE_PATH);
    std::vector<char*> argv;
    for (std::string& arg : args) {
      argv.push_back(arg.data());
    }
    argv.push_back(nullptr);

    std::filesystem::remove(log_path_);  // or a restart could read the last server's address
    pid_ = ::fork();
    if (pid_ == 0) {
      const int log = ::open(log_path_.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0600);
      ::dup2(log, STDERR_FILENO);
      // An ignored signal stays ignored in a new program, which would hide a missing
      // signal(SIGPIPE, SIG_IGN) in the server.
      std::signal(SIGPIPE, SIG_DFL);
      if (max_file_bytes != kNoLimit) {
        std::signal(SIGXFSZ, SIG_IGN);  // make the write fail instead of killing the server
        const rlimit limit = {.rlim_cur = max_file_bytes, .rlim_max = max_file_bytes};
        ::setrlimit(RLIMIT_FSIZE, &limit);
      }
      if (::chdir(folder.c_str()) == 0) {
        ::execv(argv[0], argv.data());
      }
      ::_exit(127);
    }
  }
  ~Server() { kill(); }
  Server(const Server&) = delete;
  Server& operator=(const Server&) = delete;

  // Stops it the hard way, like a power cut.
  void kill() {
    if (running()) {
      ::kill(pid_, SIGKILL);
      ::waitpid(pid_, &status_, 0);
      ended_ = true;
    }
  }

  bool running() {
    if (!ended_ && ::waitpid(pid_, &status_, WNOHANG) != 0) {
      ended_ = true;
    }
    return !ended_;
  }

  // Waits for the "listening" log line. Returns its address, or "" if it never appears.
  std::string listening_address() {
    const std::regex pattern("event=listening address=([0-9.]+:[0-9]+)\\s");
    const auto deadline = std::chrono::steady_clock::now() + kTimeout;
    while (std::chrono::steady_clock::now() < deadline) {
      const bool alive = running();
      const std::string text = log();
      std::smatch match;
      if (std::regex_search(text, match, pattern)) {
        return match[1];
      }
      if (!alive) {
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return "";
  }

  std::uint16_t port() {
    const std::string text = listening_address();
    return text.empty() ? std::uint16_t{0}
                        : static_cast<std::uint16_t>(std::stoi(text.substr(text.find(':') + 1)));
  }

  // Waits for the program to end by itself. Returns its exit code, or nothing if it is still
  // running or was killed by a signal.
  std::optional<int> exit_code() {
    const auto deadline = std::chrono::steady_clock::now() + kTimeout;
    while (running() && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (!ended_ || !WIFEXITED(status_)) {
      return std::nullopt;
    }
    return WEXITSTATUS(status_);
  }

  [[nodiscard]] std::string log() const { return read_file(log_path_); }

  // Waits until `text` is in the log. Only needed for events that no ACK follows.
  [[nodiscard]] bool logs(const std::string& text) const {
    const auto deadline = std::chrono::steady_clock::now() + kTimeout;
    while (log().find(text) == std::string::npos) {
      if (std::chrono::steady_clock::now() > deadline) {
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
  }

 private:
  std::filesystem::path log_path_;
  pid_t pid_ = -1;
  int status_ = 0;
  bool ended_ = false;
};

struct Ack {
  std::vector<std::string> msh;  // msh[i] is MSH-(i+1)
  std::vector<std::string> msa;  // msa[i] is MSA-i
};

std::vector<std::string> split(const std::string& text, char separator) {
  std::vector<std::string> parts(1);
  for (const char c : text) {
    if (c == separator) {
      parts.emplace_back();
    } else {
      parts.back() += c;
    }
  }
  return parts;
}

// One sending system.
class Client {
 public:
  explicit Client(std::uint16_t port) : fd_(::socket(AF_INET, SOCK_STREAM, 0)) {
    const timeval timeout = {.tv_sec = kTimeout.count(), .tv_usec = 0};
    ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    const sockaddr_in server = address("127.0.0.1", port);
    if (::connect(fd_, reinterpret_cast<const sockaddr*>(&server), sizeof server) == -1) {
      ADD_FAILURE() << "could not connect to port " << port;
    }
  }
  ~Client() { close(); }
  Client(const Client&) = delete;
  Client& operator=(const Client&) = delete;

  void close() {
    if (fd_ != -1) {
      ::close(std::exchange(fd_, -1));
    }
  }

  // Drops the connection at once instead of closing it politely.
  void reset() {
    const linger now = {.l_onoff = 1, .l_linger = 0};
    ::setsockopt(fd_, SOL_SOCKET, SO_LINGER, &now, sizeof now);
    close();
  }

  void send_bytes(std::string_view bytes) const {
    while (!bytes.empty()) {
      const ssize_t sent = ::write(fd_, bytes.data(), bytes.size());
      if (sent <= 0) {
        ADD_FAILURE() << "the server stopped taking data";
        return;
      }
      bytes.remove_prefix(static_cast<std::size_t>(sent));
    }
  }
  void send(const std::string& text) const { send_bytes(hl7::frame(text)); }

  // The next reply's text, or nothing if the server closed the connection or stayed silent.
  std::optional<std::string> read_reply() {
    while (frames_.empty()) {
      char buffer[4096];
      const ssize_t count = ::read(fd_, buffer, sizeof buffer);
      if (count <= 0) {
        closed_ = count == 0 || errno == ECONNRESET;
        return std::nullopt;
      }
      const auto result = decoder_.feed({buffer, static_cast<std::size_t>(count)});
      EXPECT_TRUE(result.errors.empty()) << "the reply isn't framed correctly";
      frames_.insert(frames_.end(), result.frames.begin(), result.frames.end());
    }
    std::string reply = std::move(frames_.front());
    frames_.pop_front();
    return reply;
  }

  // The next ACK, split into fields.
  std::optional<Ack> read_ack() {
    const auto reply = read_reply();
    if (!reply) {
      return std::nullopt;
    }
    const auto segments = split(*reply, '\r');
    if (segments.size() < 2) {
      ADD_FAILURE() << "the ACK has no MSA segment";
      return std::nullopt;
    }
    Ack ack = {.msh = split(segments[0], '|'), .msa = split(segments[1], '|')};
    if (ack.msh.size() < 12 || ack.msa.size() < 3) {
      ADD_FAILURE() << "the ACK is missing fields";
      return std::nullopt;
    }
    return ack;
  }

  // Did the last read_ack() end because the server closed the connection?
  [[nodiscard]] bool closed_by_server() const { return closed_; }

  // This end's "ip:port", as the server sees it.
  [[nodiscard]] std::string own_address() const {
    sockaddr_in own = {};
    socklen_t size = sizeof own;
    ::getsockname(fd_, reinterpret_cast<sockaddr*>(&own), &size);
    return "127.0.0.1:" + std::to_string(ntohs(own.sin_port));
  }

 private:
  int fd_;
  hl7::FrameDecoder decoder_;
  std::deque<std::string> frames_;
  bool closed_ = false;
};

void expect_ack(const std::optional<Ack>& ack, const std::string& code,
                const std::string& control_id) {
  ASSERT_TRUE(ack) << "no ACK for " << control_id;
  EXPECT_EQ(ack->msa[1], code);
  EXPECT_EQ(ack->msa[2], control_id);
}

// Sends one message and checks that it is accepted.
void expect_accepted(Client& client, const std::string& control_id) {
  client.send(message(control_id));
  expect_ack(client.read_ack(), "AA", control_id);
}

std::size_t count_of(const std::string& text, const std::string& part) {
  std::size_t count = 0;
  for (std::size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) {
    ++count;
  }
  return count;
}

// Gives every test its own empty folder, deleted afterwards.
class ServerTest : public testing::Test {
 protected:
  void SetUp() override {
    std::signal(SIGPIPE, SIG_IGN);  // a lost server must fail the test, not end the test program
    std::string pattern = testing::TempDir() + "/hl7_server_XXXXXX";
    ASSERT_NE(::mkdtemp(pattern.data()), nullptr);
    dir_ = pattern;
  }
  void TearDown() override {
    if (server_) {
      // A crash or a sanitizer error ends the server early.
      EXPECT_TRUE(server_->running()) << "the server died";
      server_->kill();
    }
    if (HasFailure() && server_) {
      std::cerr << "server log:\n" << server_->log().substr(0, 5000) << "\n";
    }
    server_.reset();
    if (!dir_.empty()) {
      std::filesystem::remove_all(dir_);
    }
  }

  // Starts a server on a free port and waits until it is ready.
  void start(const std::vector<std::string>& extra_args = {}, rlim_t max_file_bytes = kNoLimit,
             const std::string& listen = "127.0.0.1:0") {
    std::vector<std::string> args = {"--listen", listen, "--journal", journal_path().string()};
    args.insert(args.end(), extra_args.begin(), extra_args.end());
    server_.emplace(dir_, args, max_file_bytes);
    port_ = server_->port();
    ASSERT_NE(port_, 0) << "the server never logged event=listening";
  }

  [[nodiscard]] std::filesystem::path journal_path() const { return dir_ / "journal.jsonl"; }

  [[nodiscard]] std::vector<json> records() const {
    std::vector<json> result;
    std::ifstream in(journal_path());
    for (std::string line; std::getline(in, line);) {
      result.push_back(json::parse(line));
    }
    return result;
  }

  std::filesystem::path dir_;
  std::optional<Server> server_;
  std::uint16_t port_ = 0;
};

// --- One message, start to finish -------------------------------------------------------------

TEST_F(ServerTest, AcceptsAMessage) {
  ASSERT_NO_FATAL_FAILURE(start());
  Client client(port_);
  client.send(message("MSG1"));
  const auto ack = client.read_ack();
  ASSERT_NO_FATAL_FAILURE(expect_ack(ack, "AA", "MSG1"));
  EXPECT_TRUE(std::regex_match(ack->msh[6], std::regex("[0-9]{14}"))) << ack->msh[6];
}

TEST_F(ServerTest, JournalsTheMessageWithItsDetails) {
  ASSERT_NO_FATAL_FAILURE(start());
  Client client(port_);
  ASSERT_NO_FATAL_FAILURE(expect_accepted(client, "MSG1"));

  const auto saved = records();
  ASSERT_EQ(saved.size(), 1U);
  EXPECT_EQ(saved[0]["seq"], 1);
  EXPECT_EQ(saved[0]["control_id"], "MSG1");
  EXPECT_EQ(saved[0]["message_type"], "ADT^A01");
  EXPECT_EQ(saved[0]["raw"], message("MSG1"));
  EXPECT_EQ(saved[0]["peer"], client.own_address());
  const std::regex utc("\\d{4}-\\d{2}-\\d{2}T\\d{2}:\\d{2}:\\d{2}\\.\\d{3}Z");
  EXPECT_TRUE(std::regex_match(saved[0]["received_at"].get<std::string>(), utc));
}

// The server reads only the header. What to do with the rest is up to whoever reads the journal.
TEST_F(ServerTest, SavesAndAcceptsAMessageWithABadLine) {
  ASSERT_NO_FATAL_FAILURE(start());
  Client client(port_);
  const std::string text = message("MSG1") + "this line is not a segment\r";
  client.send(text);
  ASSERT_NO_FATAL_FAILURE(expect_ack(client.read_ack(), "AA", "MSG1"));
  const auto saved = records();
  ASSERT_EQ(saved.size(), 1U);
  EXPECT_EQ(saved[0]["raw"], text);
}

TEST_F(ServerTest, MessageIsInTheJournalBeforeItsAckArrives) {
  ASSERT_NO_FATAL_FAILURE(start());
  Client client(port_);
  for (std::size_t i = 1; i <= 20; ++i) {
    ASSERT_NO_FATAL_FAILURE(expect_accepted(client, "MSG" + std::to_string(i)));
    ASSERT_EQ(records().size(), i);
  }
}

TEST_F(ServerTest, RejectsAnUnparseableMessageWithoutJournalingIt) {
  ASSERT_NO_FATAL_FAILURE(start());
  Client client(port_);
  client.send("PID|1||1001||Silva^Ana\r");
  ASSERT_NO_FATAL_FAILURE(expect_ack(client.read_ack(), "AR", ""));
  EXPECT_TRUE(records().empty());

  expect_accepted(client, "MSG1");  // the connection is still usable
}

TEST_F(ServerTest, FailedSaveSendsNoAckAndClosesTheConnection) {
  constexpr rlim_t kLimit = 8192;
  ASSERT_NO_FATAL_FAILURE(start({}, kLimit));
  Client client(port_);
  client.send(message("BIG", std::string(2 * kLimit, 'x')));
  EXPECT_FALSE(client.read_ack());
  EXPECT_TRUE(client.closed_by_server());

  Client next(port_);
  expect_accepted(next, "MSG1");
  EXPECT_EQ(records().size(), 1U);
}

TEST_F(ServerTest, EveryAckHasItsOwnIdEvenAfterARestart) {
  std::set<std::string> ids;
  for (int run = 0; run < 2; ++run) {
    ASSERT_NO_FATAL_FAILURE(start());
    Client client(port_);
    for (int i = 0; i < 10; ++i) {
      client.send(i % 2 == 0 ? message("MSG1") : "not HL7");  // AA and AR both need an ID
      const auto ack = client.read_ack();
      ASSERT_TRUE(ack);
      EXPECT_FALSE(ack->msh[9].empty());
      EXPECT_LE(ack->msh[9].size(), 20U);  // the most HL7 2.5.1 allows in MSH-10
      ids.insert(ack->msh[9]);
    }
    server_->kill();
    if (run == 0) {
      server_.reset();
    }
  }
  server_.reset();
  EXPECT_EQ(ids.size(), 20U);
}

// --- Several messages and several clients -----------------------------------------------------

TEST_F(ServerTest, AcksComeBackInTheOrderSent) {
  ASSERT_NO_FATAL_FAILURE(start());
  Client client(port_);
  std::string batch;
  for (int i = 0; i < 25; ++i) {
    batch += hl7::frame(message("MSG" + std::to_string(i)));
  }
  client.send_bytes(batch);  // all at once, without waiting for ACKs
  for (int i = 0; i < 25; ++i) {
    ASSERT_NO_FATAL_FAILURE(expect_ack(client.read_ack(), "AA", "MSG" + std::to_string(i)));
  }
  const auto saved = records();
  ASSERT_EQ(saved.size(), 25U);
  for (std::size_t i = 0; i < saved.size(); ++i) {
    EXPECT_EQ(saved[i]["control_id"], "MSG" + std::to_string(i));
  }
}

TEST_F(ServerTest, ServesFourClientsAtOnce) {
  ASSERT_NO_FATAL_FAILURE(start());
  std::deque<Client> clients;
  for (int c = 0; c < 4; ++c) {
    clients.emplace_back(port_);
  }
  std::vector<std::thread> threads;
  for (std::size_t c = 0; c < clients.size(); ++c) {
    threads.emplace_back([&client = clients[c], c] {
      for (int i = 0; i < 25; ++i) {
        expect_accepted(client, "C" + std::to_string(c) + "-" + std::to_string(i));
      }
    });
  }
  for (std::thread& thread : threads) {
    thread.join();
  }

  std::set<std::string> expected;
  for (int c = 0; c < 4; ++c) {
    for (int i = 0; i < 25; ++i) {
      expected.insert("C" + std::to_string(c) + "-" + std::to_string(i));
    }
  }
  const auto saved = records();
  EXPECT_EQ(saved.size(), 100U);
  std::set<std::string> control_ids;
  for (const json& record : saved) {
    control_ids.insert(record["control_id"]);
  }
  EXPECT_EQ(control_ids, expected);
}

TEST_F(ServerTest, SlowClientDoesNotHoldUpTheOthers) {
  ASSERT_NO_FATAL_FAILURE(start());
  const std::string slow_message = hl7::frame(message("SLOW"));
  Client slow(port_);
  slow.send_bytes(std::string_view(slow_message).substr(0, 40));  // stops partway

  for (int i = 0; i < 3; ++i) {
    Client other(port_);
    ASSERT_NO_FATAL_FAILURE(expect_accepted(other, "MSG" + std::to_string(i)));
  }

  slow.send_bytes(std::string_view(slow_message).substr(40));
  expect_ack(slow.read_ack(), "AA", "SLOW");
}

// --- Clients that disconnect ------------------------------------------------------------------

TEST_F(ServerTest, DisconnectsDoNotAffectOthers) {
  ASSERT_NO_FATAL_FAILURE(start());
  Client steady(port_);
  ASSERT_NO_FATAL_FAILURE(expect_accepted(steady, "BEFORE"));

  Client polite(port_);
  ASSERT_NO_FATAL_FAILURE(expect_accepted(polite, "POLITE"));
  polite.close();
  Client silent(port_);
  silent.close();
  Client partway(port_);
  partway.send_bytes("\x0BMSH|^~\\&|REGSYS");
  partway.close();
  Client abrupt(port_);
  abrupt.send_bytes("\x0BMSH|^~\\&|REGSYS");
  abrupt.reset();

  ASSERT_NO_FATAL_FAILURE(expect_accepted(steady, "AFTER"));
  Client late(port_);
  ASSERT_NO_FATAL_FAILURE(expect_accepted(late, "LATE"));
  EXPECT_EQ(records().size(), 4U);  // the two partial messages were dropped
}

TEST_F(ServerTest, SurvivesWritingToAClientThatLeft) {
  ASSERT_NO_FATAL_FAILURE(start());
  std::string batch;
  for (int i = 0; i < 20; ++i) {
    batch += hl7::frame(message("GONE" + std::to_string(i)));
  }
  // The server is still sending ACKs when this client is gone. Without ignoring SIGPIPE, one of
  // those writes kills it. Three rounds, because it depends on timing.
  for (int round = 0; round < 3; ++round) {
    Client leaver(port_);
    leaver.send_bytes(batch);
    leaver.close();
    Client next(port_);
    ASSERT_NO_FATAL_FAILURE(expect_accepted(next, "MSG" + std::to_string(round)));
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(200));  // let the last writes happen
  EXPECT_TRUE(server_->running());
}

TEST_F(ServerTest, ClosesConnectionsThatGoQuiet) {
  ASSERT_NO_FATAL_FAILURE(start({"--idle-timeout-seconds", "1"}));
  Client silent(port_);
  Client partway(port_);
  partway.send_bytes("\x0BMSH|^~\\&|REGSYS");
  Client busy(port_);
  // Busy for longer than the limit in total, but never quiet for that long.
  for (int i = 0; i < 6; ++i) {
    ASSERT_NO_FATAL_FAILURE(expect_accepted(busy, "MSG" + std::to_string(i)));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
  }
  EXPECT_FALSE(silent.read_ack());
  EXPECT_TRUE(silent.closed_by_server());
  EXPECT_FALSE(partway.read_ack());
  EXPECT_TRUE(partway.closed_by_server());
}

// --- Starting up ------------------------------------------------------------------------------

TEST_F(ServerTest, ListensOnTheGivenAddress) {
  // Find a free port, then ask for exactly that one.
  ASSERT_NO_FATAL_FAILURE(start());
  const std::string wanted = "127.0.0.1:" + std::to_string(port_);
  server_.reset();

  ASSERT_NO_FATAL_FAILURE(start({}, kNoLimit, wanted));
  EXPECT_EQ(server_->listening_address(), wanted);
  Client client(port_);
  expect_accepted(client, "MSG1");
}

TEST_F(ServerTest, ListensOnPort2575ByDefault) {
  const int probe = ::socket(AF_INET, SOCK_STREAM, 0);
  const int on = 1;
  ::setsockopt(probe, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
  const sockaddr_in wanted = address("0.0.0.0", 2575);
  const int bound = ::bind(probe, reinterpret_cast<const sockaddr*>(&wanted), sizeof wanted);
  ::close(probe);
  if (bound == -1) {
    GTEST_SKIP() << "port 2575 is already in use on this machine";
  }
  server_.emplace(dir_, std::vector<std::string>{"--journal", journal_path().string()});
  EXPECT_EQ(server_->listening_address(), "0.0.0.0:2575");
}

TEST_F(ServerTest, CreatesTheDefaultJournalAndItsFolder) {
  server_.emplace(dir_, std::vector<std::string>{"--listen", "127.0.0.1:0"});
  const std::uint16_t port = server_->port();
  ASSERT_NE(port, 0) << "the server never logged event=listening";
  Client client(port);
  ASSERT_NO_FATAL_FAILURE(expect_accepted(client, "MSG1"));
  EXPECT_FALSE(read_file(dir_ / "data" / "journal.jsonl").empty());
}

TEST_F(ServerTest, MaxFrameBytesLimitsTheMessageSize) {
  ASSERT_NO_FATAL_FAILURE(start({"--max-frame-bytes", "200"}));
  Client client(port_);
  client.send(message("BIG", std::string(200, 'x')));
  expect_accepted(client, "MSG1");  // the next ACK is for MSG1: BIG got none
  EXPECT_EQ(records().size(), 1U);
}

TEST_F(ServerTest, RestartsOnTheSamePortAndContinuesTheJournal) {
  ASSERT_NO_FATAL_FAILURE(start());
  const std::string same = "127.0.0.1:" + std::to_string(port_);
  Client before(port_);
  ASSERT_NO_FATAL_FAILURE(expect_accepted(before, "MSG1"));
  server_.reset();  // killed while a client is connected

  ASSERT_NO_FATAL_FAILURE(start({}, kNoLimit, same));
  Client after(port_);
  ASSERT_NO_FATAL_FAILURE(expect_accepted(after, "MSG2"));
  const auto saved = records();
  ASSERT_EQ(saved.size(), 2U);
  EXPECT_EQ(saved[1]["seq"], 2);
}

TEST_F(ServerTest, PortInUseIsAnError) {
  ASSERT_NO_FATAL_FAILURE(start());
  const std::filesystem::path folder = dir_ / "second";
  std::filesystem::create_directory(folder);
  Server second(folder, {"--listen", "127.0.0.1:" + std::to_string(port_)});
  const auto code = second.exit_code();
  ASSERT_TRUE(code) << "it should exit by itself";
  EXPECT_NE(*code, 0);
  EXPECT_NE(second.log().find("level=error"), std::string::npos) << second.log();
}

// The first copy may be halfway through a record. To a second copy, that looks like a torn line.
TEST_F(ServerTest, SecondCopyLeavesTheJournalAlone) {
  ASSERT_NO_FATAL_FAILURE(start());
  const std::filesystem::path folder = dir_ / "second";
  std::filesystem::create_directory(folder);
  const std::string half_written = R"({"seq":1,"received_at":"2026)";
  std::ofstream(folder / "journal.jsonl", std::ios::binary) << half_written;

  Server second(folder, {"--listen", "127.0.0.1:" + std::to_string(port_), "--journal",
                         (folder / "journal.jsonl").string()});
  ASSERT_TRUE(second.exit_code()) << "it should exit by itself";
  EXPECT_EQ(read_file(folder / "journal.jsonl"), half_written);
}

TEST_F(ServerTest, BadFlagsExitWithAUsageMessage) {
  const std::vector<std::vector<std::string>> cases = {
      {"--listen", "nonsense"},
      {"--listen", "127.0.0.1"},
      {"--listen", "127.0.0.1:"},
      {"--listen", ":2575"},
      {"--listen", "127.0.0.1:65536"},
      {"--listen", "127.0.0.1:-1"},
      {"--listen", "127.0.0.1:12x"},
      {"--listen", "300.0.0.1:0"},
      {"--listen", ""},
      {"--listen"},
      {"--journal"},
      {"--max-frame-bytes", "abc"},
      {"--max-frame-bytes", "0"},
      {"--max-frame-bytes", "-5"},
      {"--max-frame-bytes", "99999999999999999999999"},
      {"--idle-timeout-seconds", "abc"},
      {"--idle-timeout-seconds", "0"},
      {"--idle-timeout-seconds", "-5"},
      {"--idle-timeout-seconds"},
      {"--port", "2575"},
      {"extra"},
  };
  for (const auto& args : cases) {
    std::string shown;
    for (const std::string& arg : args) {
      shown += arg + " ";
    }
    SCOPED_TRACE(shown);
    Server server(dir_, args);
    const auto code = server.exit_code();
    ASSERT_TRUE(code) << "it should exit by itself";
    EXPECT_NE(*code, 0);
    EXPECT_NE(server.log().find("usage: hl7-engine"), std::string::npos) << server.log();
  }
  EXPECT_FALSE(std::filesystem::exists(dir_ / "data"));  // it stopped before touching the disk
}

// --- Bad input (issue #6) ---------------------------------------------------------------------
// Each test sends something bad, then a good message on the same connection.

TEST_F(ServerTest, JunkIsDroppedAndWarnedAboutOnce) {
  ASSERT_NO_FATAL_FAILURE(start());
  Client client(port_);
  client.send_bytes("GET / HTTP/1.1\r\nHost: hospital\r\n\r\n");
  ASSERT_NO_FATAL_FAILURE(expect_accepted(client, "MSG1"));
  EXPECT_EQ(count_of(server_->log(), "level=warn event=bad_frame"), 1U);
  EXPECT_EQ(count_of(server_->log(), "reason=junk_before_start"), 1U);
  EXPECT_EQ(records().size(), 1U);
}

TEST_F(ServerTest, OversizedFrameIsDroppedAndWarnedAboutOnce) {
  ASSERT_NO_FATAL_FAILURE(start({"--max-frame-bytes", "1000"}));
  Client client(port_);
  client.send(message("BIG", std::string(100'000, 'x')));  // takes the server several reads
  ASSERT_NO_FATAL_FAILURE(expect_accepted(client, "MSG1"));
  EXPECT_EQ(count_of(server_->log(), "level=warn event=bad_frame"), 1U);
  EXPECT_EQ(count_of(server_->log(), "reason=frame_too_large"), 1U);
  EXPECT_EQ(records().size(), 1U);
}

TEST_F(ServerTest, FrameWithABadEndingIsDroppedAndWarnedAbout) {
  ASSERT_NO_FATAL_FAILURE(start());
  Client client(port_);
  client.send_bytes("\x0B" + message("BAD") + "\x1C");  // the final \r is missing
  ASSERT_NO_FATAL_FAILURE(expect_accepted(client, "MSG1"));
  EXPECT_EQ(count_of(server_->log(), "level=warn event=bad_frame"), 1U);
  EXPECT_EQ(count_of(server_->log(), "reason=bad_terminator"), 1U);
  EXPECT_EQ(records().size(), 1U);
}

TEST_F(ServerTest, FrameThatStartsOverIsDroppedAndWarnedAbout) {
  ASSERT_NO_FATAL_FAILURE(start());
  Client client(port_);
  client.send_bytes("\x0BMSH|^~\\&|REGSYS");  // cut off, then a new message starts
  ASSERT_NO_FATAL_FAILURE(expect_accepted(client, "MSG1"));
  EXPECT_EQ(count_of(server_->log(), "level=warn event=bad_frame"), 1U);
  EXPECT_EQ(count_of(server_->log(), "reason=start_inside_frame"), 1U);
  EXPECT_EQ(records().size(), 1U);
}

TEST_F(ServerTest, LeavingPartwayDropsTheMessageAndEndsTheConnection) {
  ASSERT_NO_FATAL_FAILURE(start());
  Client client(port_);
  const std::string peer = client.own_address();
  client.send_bytes("\x0B" + message("PARTIAL"));  // everything but the ending
  client.close();
  EXPECT_TRUE(server_->logs("level=info event=disconnected peer=" + peer));
  EXPECT_TRUE(records().empty());

  Client next(port_);
  expect_accepted(next, "MSG1");
}

TEST_F(ServerTest, MessageStaysSavedWhenItsSenderLeavesBeforeTheAck) {
  ASSERT_NO_FATAL_FAILURE(start());
  Client leaver(port_);
  leaver.send(message("LEFT"));
  leaver.close();
  ASSERT_TRUE(server_->logs("event=message_accepted"));

  Client next(port_);
  ASSERT_NO_FATAL_FAILURE(expect_accepted(next, "MSG1"));
  const auto saved = records();
  ASSERT_EQ(saved.size(), 2U);
  EXPECT_EQ(saved[0]["raw"], message("LEFT"));
}

TEST_F(ServerTest, ErrorOnOneConnectionIsLoggedAndTheOthersKeepGoing) {
  constexpr rlim_t kLimit = 8192;
  ASSERT_NO_FATAL_FAILURE(start({}, kLimit));
  Client steady(port_);
  ASSERT_NO_FATAL_FAILURE(expect_accepted(steady, "BEFORE"));

  Client unlucky(port_);
  const std::string peer = unlucky.own_address();
  unlucky.send(message("BIG", std::string(2 * kLimit, 'x')));  // can't be saved
  EXPECT_FALSE(unlucky.read_ack());
  EXPECT_TRUE(server_->logs("level=error event=connection_failed peer=" + peer));

  expect_accepted(steady, "AFTER");  // a connection that was already open
}

// One sender's mistakes must not fill the disk: then nobody's messages could be saved.
TEST_F(ServerTest, ManyBadFramesDoNotFloodTheLog) {
  ASSERT_NO_FATAL_FAILURE(start());
  constexpr std::size_t kStarts = 200'000;
  Client client(port_);
  client.send_bytes(std::string(kStarts, '\x0B'));  // each one drops the frame before it
  ASSERT_NO_FATAL_FAILURE(expect_accepted(client, "MSG1"));

  const std::string log = server_->log();
  ASSERT_LT(log.size(), kStarts) << "more log than the sender sent";
  // Lines are combined, but every bad frame is still counted.
  const std::regex counted("event=bad_frame [^\n]*reason=start_inside_frame count=([0-9]+)");
  std::size_t total = 0;
  for (std::sregex_iterator it(log.begin(), log.end(), counted), end; it != end; ++it) {
    total += std::stoul((*it)[1]);
  }
  EXPECT_EQ(total, kStarts);
}

// The seed is fixed, so a failure happens again on the next run.
TEST_F(ServerTest, RandomBytesNeverStopTheServer) {
  ASSERT_NO_FATAL_FAILURE(start({"--max-frame-bytes", "500"}));
  std::mt19937 random(6);  // NOLINT: the same numbers every time, on purpose
  const auto pick = [&random](std::size_t limit) { return random() % limit; };
  const std::string special = "\x0B\x1C\r\n|^~\\&";

  for (int round = 0; round < 50; ++round) {
    std::string bytes;
    if (round % 2 == 0) {  // noise, with plenty of the bytes that mean something
      for (int i = 0; i < 2000; ++i) {
        bytes += pick(4) == 0 ? special[pick(special.size())] : static_cast<char>(pick(256));
      }
    } else {  // good messages with a few bytes changed
      for (int i = 0; i < 10; ++i) {
        std::string damaged = hl7::frame(message("DAMAGED"));
        for (int change = 0; change < 3; ++change) {
          damaged[pick(damaged.size())] = special[pick(special.size())];
        }
        bytes += damaged;
      }
    }
    Client client(port_);
    client.send_bytes(bytes);
    if (round % 5 == 0) {
      continue;  // leave without reading anything
    }
    // A start byte always begins a new message, so this one must get through.
    const std::string last = "LAST" + std::to_string(round);
    client.send(message(last));
    std::optional<std::string> reply;
    do {
      reply = client.read_reply();
      ASSERT_TRUE(reply) << "no ACK for the good message in round " << round;
    } while (reply->find("MSA|AA|" + last + "\r") == std::string::npos);
  }
}

// --- The log (issue #6) -----------------------------------------------------------------------

TEST_F(ServerTest, AcceptedMessageIsLoggedWithItsDetails) {
  ASSERT_NO_FATAL_FAILURE(start());
  Client client(port_);
  ASSERT_NO_FATAL_FAILURE(expect_accepted(client, "MSG1"));
  const std::string expected =
      "level=info event=message_accepted peer=" + client.own_address() +
      " control_id=MSG1 type=ADT^A01 bytes=" + std::to_string(message("MSG1").size()) +
      " seq=1 sync_ms=";
  EXPECT_EQ(count_of(server_->log(), expected), 1U) << server_->log();
}

// Causes every event a sender can cause. Nothing the sender wrote may show up, except the control
// ID and message type of an accepted message.
TEST_F(ServerTest, LogHasOneLinePerEventAndNoPatientData) {
  constexpr rlim_t kLimit = 8192;
  ASSERT_NO_FATAL_FAILURE(
      start({"--idle-timeout-seconds", "1", "--max-frame-bytes", "50000"}, kLimit));
  const std::string patient = "PID|1||1001||Silva^Ana\r";
  Client client(port_);
  client.send_bytes(patient);                              // junk
  client.send_bytes("\x0B" + patient);                     // starts over
  client.send_bytes("\x0B" + patient + "\x1C");            // bad ending
  client.send(message("HUGE", std::string(60'000, 'x')));  // too large
  client.send(patient);                                    // rejected
  ASSERT_NO_FATAL_FAILURE(expect_ack(client.read_ack(), "AR", ""));
  ASSERT_NO_FATAL_FAILURE(expect_accepted(client, "MSG1"));
  client.send(message("BIG", std::string(2 * kLimit, 'x')));  // can't be saved
  EXPECT_FALSE(client.read_ack());
  Client quiet(port_);
  quiet.send_bytes("\x0B" + patient);  // goes quiet partway
  EXPECT_FALSE(quiet.read_ack());
  Client leaver(port_);
  leaver.close();
  EXPECT_TRUE(server_->logs("event=disconnected"));

  const std::string log = server_->log();
  for (const std::string event :
       {"listening", "connected", "message_accepted", "message_rejected", "bad_frame",
        "connection_failed", "idle_timeout", "disconnected"}) {
    EXPECT_NE(log.find(" event=" + event + " "), std::string::npos) << event << " is missing";
  }
  for (const std::string secret : {"Silva", "Ana", "1001", "PID", "REGSYS", "xxx"}) {
    EXPECT_EQ(log.find(secret), std::string::npos) << secret << " is in the log";
  }
  const std::regex line("level=(info|warn|error) event=[a-z_]+( [a-z_]+=[^ =]+)+");
  for (const std::string& text : split(log, '\n')) {
    EXPECT_TRUE(text.empty() || std::regex_match(text, line)) << text;
  }
}

// Some senders end lines with \n instead of \r. If the header has fields missing too, the next
// line's fields must not be taken for the message type and control ID, which are logged.
TEST_F(ServerTest, PatientDataAfterANewlineIsNotLogged) {
  ASSERT_NO_FATAL_FAILURE(start());
  Client client(port_);
  client.send("MSH|^~\\&|REGSYS|20261228\nPID|1||1001||Silva^Ana|Costa^Maria|19800115\n");
  EXPECT_TRUE(client.read_reply());
  const std::string log = server_->log();
  EXPECT_EQ(log.find("Silva"), std::string::npos) << log;
  EXPECT_EQ(log.find("Costa"), std::string::npos) << log;
}

TEST_F(ServerTest, SenderCannotAddLinesOrFieldsToTheLog) {
  ASSERT_NO_FATAL_FAILURE(start());
  Client client(port_);
  const std::string id = "X seq=99\tlevel=error";
  client.send(message(id));
  ASSERT_NO_FATAL_FAILURE(expect_ack(client.read_ack(), "AA", id));  // the ACK keeps it exactly
  const std::string log = server_->log();
  EXPECT_EQ(count_of(log, "seq=99"), 0U) << log;
  EXPECT_EQ(count_of(log, "level=error"), 0U) << log;
}

TEST_F(ServerTest, VeryLongControlIdIsCutShortInTheLog) {
  ASSERT_NO_FATAL_FAILURE(start());
  Client client(port_);
  const std::string id(5000, 'A');
  client.send(message(id));
  ASSERT_NO_FATAL_FAILURE(expect_ack(client.read_ack(), "AA", id));  // the ACK keeps all of it
  const std::string log = server_->log();
  EXPECT_NE(log.find("control_id=" + std::string(64, 'A')), std::string::npos);
  EXPECT_EQ(log.find(std::string(65, 'A')), std::string::npos) << "more than 64 characters";
}

}  // namespace
