#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

#include "hl7engine/ack.hpp"
#include "hl7engine/journal.hpp"
#include "hl7engine/mllp.hpp"
#include "hl7engine/msh.hpp"
#include "hl7engine/unique_fd.hpp"
#include "hl7engine/write_all.hpp"

namespace {

using std::chrono::system_clock;

// --- Logging ----------------------------------------------------------------------------------

// Longer values are cut in the log, so a sender can't fill it with one huge control ID.
constexpr std::size_t kMaxLoggedValue = 64;

// One key=value line per event. Never pass message contents: they hold patient data.
void log(std::string_view level, std::string_view event,
         std::initializer_list<std::pair<std::string_view, std::string_view>> fields) {
  std::string line = "level=";
  line += level;
  line += " event=";
  line += event;
  for (const auto& [key, value] : fields) {
    line += ' ';
    line += key;
    line += '=';
    for (const char c : value.substr(0, kMaxLoggedValue)) {
      // Some values come from the sender. Keep them from adding fields or lines of their own.
      line += (c > ' ' && c <= '~' && c != '=') ? c : '_';
    }
  }
  line += '\n';
  std::cerr << line;  // in one piece, so lines from different threads don't mix
}

// --- Command line -----------------------------------------------------------------------------

struct Options {
  sockaddr_in listen = {};
  std::filesystem::path journal = "./data/journal.jsonl";
  std::size_t max_frame_bytes = hl7::kDefaultMaxFrameBytes;
  int idle_timeout_seconds = 60;
};

template <typename Number>
bool parse_number(std::string_view text, Number& number) {
  const char* const begin = text.data();
  const char* const end = begin + text.size();
  const auto [stop, error] = std::from_chars(begin, end, number);
  return error == std::errc{} && stop == end;
}

// Reads "ip:port", for example "127.0.0.1:2575".
bool parse_address(std::string_view text, sockaddr_in& address) {
  const std::size_t colon = text.find(':');
  std::uint16_t port = 0;
  if (colon == std::string_view::npos || !parse_number(text.substr(colon + 1), port)) {
    return false;
  }
  address.sin_family = AF_INET;
  address.sin_port = htons(port);
  const std::string ip(text.substr(0, colon));
  return ::inet_pton(AF_INET, ip.c_str(), &address.sin_addr) == 1;
}

// Returns nothing if any flag or value is wrong.
std::optional<Options> parse_options(int argc, char** argv) {
  Options options;
  parse_address("0.0.0.0:2575", options.listen);
  for (int i = 1; i < argc; i += 2) {
    if (i + 1 == argc) {
      return std::nullopt;  // the last flag has no value
    }
    const std::string_view flag = argv[i];
    const std::string_view value = argv[i + 1];
    bool ok = false;
    if (flag == "--listen") {
      ok = parse_address(value, options.listen);
    } else if (flag == "--journal") {
      options.journal = value;
      ok = !value.empty();
    } else if (flag == "--max-frame-bytes") {
      ok = parse_number(value, options.max_frame_bytes) && options.max_frame_bytes > 0;
    } else if (flag == "--idle-timeout-seconds") {
      ok = parse_number(value, options.idle_timeout_seconds) && options.idle_timeout_seconds > 0;
    }
    if (!ok) {
      return std::nullopt;
    }
  }
  return options;
}

// --- Sockets ----------------------------------------------------------------------------------

// Turns a failed system call (-1) into an exception.
int check(int result, const char* what) {
  if (result == -1) {
    throw std::system_error(errno, std::generic_category(), what);
  }
  return result;
}

std::string to_text(const sockaddr_in& address) {
  std::array<char, INET_ADDRSTRLEN> ip = {};
  ::inet_ntop(AF_INET, &address.sin_addr, ip.data(), ip.size());
  return std::format("{}:{}", ip.data(), ntohs(address.sin_port));
}

hl7::UniqueFd open_listener(const sockaddr_in& address) {
  hl7::UniqueFd listener(check(::socket(AF_INET, SOCK_STREAM, 0), "socket"));
  // Without this, the port can stay blocked for a while after a restart.
  const int on = 1;
  check(::setsockopt(listener.get(), SOL_SOCKET, SO_REUSEADDR, &on, sizeof on), "setsockopt");
  check(::bind(listener.get(), reinterpret_cast<const sockaddr*>(&address), sizeof address),
        "bind");
  check(::listen(listener.get(), SOMAXCONN), "listen");
  return listener;
}

// The address really in use: with port 0, the system picked the port.
std::string address_of(const hl7::UniqueFd& listener) {
  sockaddr_in address = {};
  socklen_t size = sizeof address;
  check(::getsockname(listener.get(), reinterpret_cast<sockaddr*>(&address), &size), "getsockname");
  return to_text(address);
}

// --- Handling messages ------------------------------------------------------------------------

// A new MSH-10 for each ACK. Counting starts at the current time in microseconds, so IDs aren't
// repeated after a restart.
// ponytail: relies on the clock not being set back between runs. Save the counter if that matters.
std::string next_ack_id() {
  static std::atomic<std::int64_t> next =
      std::chrono::floor<std::chrono::microseconds>(system_clock::now()).time_since_epoch().count();
  return std::to_string(next++);
}

std::string_view describe(hl7::FrameError error) {
  switch (error) {
    case hl7::FrameError::JunkBeforeStart:
      return "junk_before_start";
    case hl7::FrameError::FrameTooLarge:
      return "frame_too_large";
    case hl7::FrameError::BadTerminator:
      return "bad_terminator";
    case hl7::FrameError::StartInsideFrame:
      break;
  }
  return "start_inside_frame";
}

// Returns the reply. Throws if the message couldn't be saved: then there must be no reply, so the
// sender keeps its copy and sends it again.
std::string handle_message(std::string_view message, std::string_view peer, hl7::Journal& journal) {
  const auto now = system_clock::now();
  const std::string ack_time =
      std::format("{:%Y%m%d%H%M%S}", std::chrono::floor<std::chrono::seconds>(now));
  const std::string bytes = std::to_string(message.size());

  const auto header = hl7::parse_msh(message);
  if (!header) {
    log("warn", "message_rejected", {{"peer", peer}, {"bytes", bytes}});
    return hl7::build_ack(hl7::MshHeader{}, hl7::AckCode::Reject, next_ack_id(), ack_time);
  }

  const std::string received_at =
      std::format("{:%FT%T}Z", std::chrono::floor<std::chrono::milliseconds>(now));
  const auto start = std::chrono::steady_clock::now();
  const std::uint64_t seq = journal.append({.received_at = received_at,
                                            .peer = peer,
                                            .control_id = header->control_id,
                                            .message_type = header->message_type,
                                            .raw = message});
  const std::chrono::duration<double, std::milli> took = std::chrono::steady_clock::now() - start;
  log("info", "message_accepted",
      {{"peer", peer},
       {"control_id", header->control_id},
       {"type", header->message_type},
       {"bytes", bytes},
       {"seq", std::to_string(seq)},
       {"sync_ms", std::format("{:.1f}", took.count())}});
  return hl7::build_ack(*header, hl7::AckCode::Accept, next_ack_id(), ack_time);
}

// Serves one sender until it leaves or goes quiet. Messages are handled one at a time, in order.
void serve(int fd, std::string_view peer, const Options& options, hl7::Journal& journal) {
  const timeval timeout = {.tv_sec = options.idle_timeout_seconds, .tv_usec = 0};
  check(::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout), "setsockopt");

  hl7::FrameDecoder decoder(options.max_frame_bytes);
  std::array<char, 16384> buffer = {};
  while (true) {
    const ssize_t count = ::read(fd, buffer.data(), buffer.size());
    if (count == 0) {
      log("info", "disconnected", {{"peer", peer}});
      return;
    }
    if (count == -1) {
      if (errno == EINTR) {
        continue;
      }
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        log("info", "idle_timeout", {{"peer", peer}});
        return;
      }
      throw std::system_error(errno, std::generic_category(), "read");
    }
    const auto result = decoder.feed({buffer.data(), static_cast<std::size_t>(count)});
    // One line per reason, not per error: a single read can hold thousands of errors, and a log
    // that fills the disk would stop the journal too.
    std::map<hl7::FrameError, std::size_t> error_counts;
    for (const hl7::FrameError error : result.errors) {
      ++error_counts[error];
    }
    for (const auto& [error, times] : error_counts) {
      log("warn", "bad_frame",
          {{"peer", peer}, {"reason", describe(error)}, {"count", std::to_string(times)}});
    }
    for (const std::string& message : result.frames) {
      hl7::write_all(fd, hl7::frame(handle_message(message, peer, journal)));
    }
  }
}

// Runs on the connection's own thread. Nothing may escape: that would end the whole program.
void handle_connection(const hl7::UniqueFd& connection, const std::string& peer,
                       const Options& options, hl7::Journal& journal) {
  try {
    log("info", "connected", {{"peer", peer}});
    serve(connection.get(), peer, options, journal);
  } catch (const std::system_error& error) {
    if (error.code() == std::errc::broken_pipe || error.code() == std::errc::connection_reset) {
      log("info", "disconnected", {{"peer", peer}});  // the sender left without saying goodbye
    } else {
      log("error", "connection_failed", {{"peer", peer}, {"error", error.what()}});
    }
  } catch (const std::exception& error) {
    log("error", "connection_failed", {{"peer", peer}, {"error", error.what()}});
  }
}

// Never returns, so the detached threads can safely use `options` and `journal`.
[[noreturn]] void accept_forever(const hl7::UniqueFd& listener, const Options& options,
                                 hl7::Journal& journal) {
  while (true) {
    try {
      sockaddr_in peer = {};
      socklen_t size = sizeof peer;
      hl7::UniqueFd connection(
          check(::accept(listener.get(), reinterpret_cast<sockaddr*>(&peer), &size), "accept"));
      std::thread([connection = std::move(connection), peer = to_text(peer), &options, &journal] {
        handle_connection(connection, peer, options, journal);
      }).detach();
    } catch (const std::exception& error) {
      // For example, too many open connections. Wait a little for some to close.
      log("error", "accept_failed", {{"error", error.what()}});
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
  }
}

}  // namespace

int main(int argc, char** argv) {
  try {
    const auto options = parse_options(argc, argv);
    if (!options) {
      std::cerr << "usage: hl7-engine [--listen IP:PORT] [--journal PATH] [--max-frame-bytes N] "
                   "[--idle-timeout-seconds N]\n";
      return 2;
    }
    // Writing to a sender that left now returns an error instead of ending the program.
    std::signal(SIGPIPE, SIG_IGN);

    // Claim the port first: a second copy started by accident then stops here, before it can
    // "repair" a journal the first copy is still writing.
    const hl7::UniqueFd listener = open_listener(options->listen);
    if (options->journal.has_parent_path()) {
      std::filesystem::create_directories(options->journal.parent_path());
    }
    hl7::Journal journal(options->journal);
    log("info", "listening", {{"address", address_of(listener)}, {"version", HL7ENGINE_VERSION}});
    accept_forever(listener, *options, journal);
  } catch (const std::exception& error) {
    // Not log(): it allocates memory, and an exception here would have no handler.
    std::fprintf(stderr, "level=error event=startup_failed error=\"%s\"\n", error.what());
    return 1;
  }
}
