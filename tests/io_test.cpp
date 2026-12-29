// Tests for UniqueFd and write_all (issue #1, M0 task 6).
// To work through them one at a time while implementing:
//   ctest --preset dev -R UniqueFd.ClosesWhenDestroyed

#include <fcntl.h>
#include <gtest/gtest.h>
#include <pthread.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <type_traits>
#include <utility>

#include "hl7engine/unique_fd.hpp"
#include "hl7engine/write_all.hpp"

using hl7::UniqueFd;
using hl7::write_all;

namespace {

static_assert(!std::is_copy_constructible_v<UniqueFd>);
static_assert(!std::is_copy_assignable_v<UniqueFd>);
static_assert(std::is_nothrow_move_constructible_v<UniqueFd>);
static_assert(std::is_nothrow_move_assignable_v<UniqueFd>);

int open_something() { return ::open("/dev/null", O_RDONLY | O_CLOEXEC); }
bool is_open(int fd) { return ::fcntl(fd, F_GETFD) != -1; }

TEST(UniqueFd, ClosesWhenDestroyed) {
  const int raw = open_something();
  {
    const UniqueFd fd(raw);
    EXPECT_EQ(fd.get(), raw);
    EXPECT_TRUE(is_open(raw));
  }
  EXPECT_FALSE(is_open(raw));
}

TEST(UniqueFd, ClosesOnEarlyReturnAndException) {
  int raw = -1;
  const auto return_early = [&raw] {
    const UniqueFd fd(raw = open_something());
    return;
  };
  return_early();
  EXPECT_FALSE(is_open(raw));

  const auto fail = [&raw] {
    const UniqueFd fd(raw = open_something());
    throw std::runtime_error("failed");
  };
  EXPECT_THROW(fail(), std::runtime_error);
  EXPECT_FALSE(is_open(raw));
}

TEST(UniqueFd, MovingHandsOverTheDescriptor) {
  const int raw = open_something();
  UniqueFd from(raw);
  {
    const UniqueFd to(std::move(from));
    EXPECT_EQ(to.get(), raw);
    EXPECT_EQ(from.get(), -1);  // NOLINT(bugprone-use-after-move)
    EXPECT_TRUE(is_open(raw));
  }
  EXPECT_FALSE(is_open(raw));
}

// The dangerous case: the number is reused by another connection, and a second close hits that.
TEST(UniqueFd, MovedFromObjectDoesNotCloseAReusedNumber) {
  const int raw = open_something();
  {
    UniqueFd from(raw);
    {
      const UniqueFd to(std::move(from));
      EXPECT_EQ(to.get(), raw);
    }
    const int other = open_something();
    ASSERT_EQ(::dup2(other, raw), raw);  // now `raw` belongs to someone else
    if (other != raw) {
      ::close(other);
    }
  }
  EXPECT_TRUE(is_open(raw));
  ::close(raw);
}

TEST(UniqueFd, MoveAssignmentClosesTheOldDescriptor) {
  const int old_raw = open_something();
  const int new_raw = open_something();
  {
    UniqueFd target(old_raw);
    UniqueFd source(new_raw);
    target = std::move(source);
    EXPECT_FALSE(is_open(old_raw));
    EXPECT_TRUE(is_open(new_raw));
    EXPECT_EQ(target.get(), new_raw);
  }
  EXPECT_FALSE(is_open(new_raw));
}

TEST(UniqueFd, AssigningToItselfKeepsItOpen) {
  const int raw = open_something();
  UniqueFd fd(raw);
  UniqueFd& same = fd;
  fd = std::move(same);
  EXPECT_EQ(fd.get(), raw);
  EXPECT_TRUE(is_open(raw));
}

void do_nothing(int /*signal*/) {}

// A signal makes a blocked write() return early: with a short count if some bytes were taken,
// with EINTR if none were. A slow reader and many signals produce both.
TEST(WriteAll, DeliversEveryByteDespiteShortWritesAndSignals) {
  struct sigaction action = {};
  struct sigaction old_action = {};
  action.sa_handler = do_nothing;  // no SA_RESTART, so write() really is interrupted
  ::sigaction(SIGUSR1, &action, &old_action);

  std::string data(std::size_t{1024} * 1024, '\0');
  for (std::size_t i = 0; i < data.size(); ++i) {
    data[i] = static_cast<char>(i % 251);  // a lost or repeated piece shifts the pattern
  }
  std::array<int, 2> ends = {};
  ASSERT_EQ(::pipe(ends.data()), 0);

  std::atomic<bool> done = false;
  std::atomic<bool> finished = false;
  std::thread writer([&] {
    try {
      write_all(ends[1], data);
    } catch (const std::system_error& error) {
      ADD_FAILURE() << error.what();
    }
    ::close(ends[1]);
    done = true;
    while (!finished) {  // stay alive until no more signals are coming
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  });
  std::thread interrupter([&] {
    while (!done) {
      ::pthread_kill(writer.native_handle(), SIGUSR1);
      std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    finished = true;
  });

  std::string received;
  std::array<char, 8192> buffer = {};
  ssize_t count = 0;
  while ((count = ::read(ends[0], buffer.data(), buffer.size())) > 0) {
    received.append(buffer.data(), static_cast<std::size_t>(count));
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  interrupter.join();
  writer.join();
  ::close(ends[0]);
  ::sigaction(SIGUSR1, &old_action, nullptr);
  EXPECT_TRUE(received == data) << "received " << received.size() << " of " << data.size();
}

TEST(WriteAll, ThrowsBrokenPipeWhenTheOtherEndIsClosed) {
  const auto old_handler = std::signal(SIGPIPE, SIG_IGN);
  std::array<int, 2> ends = {};
  ASSERT_EQ(::pipe(ends.data()), 0);
  ::close(ends[0]);
  try {
    write_all(ends[1], "hello");
    ADD_FAILURE() << "it should have thrown";
  } catch (const std::system_error& error) {
    EXPECT_EQ(error.code().value(), EPIPE);
  }
  ::close(ends[1]);
  std::signal(SIGPIPE, old_handler);
}

TEST(WriteAll, EmptyDataWritesNothing) {
  EXPECT_NO_THROW(write_all(-1, ""));  // a write to -1 would fail
}

}  // namespace
