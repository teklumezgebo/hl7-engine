#include <gtest/gtest.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>

#include "hl7engine/durable_sync.hpp"
#include "hl7engine/mllp.hpp"

TEST(Frame, WrapsMessageInMllpBytes) {
  EXPECT_EQ(hl7::frame("MSH|x"), std::string("\x0B"
                                             "MSH|x"
                                             "\x1C\x0D"));
}

TEST(DurableSync, SucceedsOnRegularFile) {
  std::string path = (std::filesystem::temp_directory_path() / "hl7engine_sync_XXXXXX").string();
  const int fd = ::mkstemp(path.data());
  ASSERT_NE(fd, -1);
  ASSERT_EQ(::write(fd, "x", 1), 1);
  EXPECT_NO_THROW(hl7::durable_sync(fd));
  ::close(fd);
  std::filesystem::remove(path);
}

TEST(DurableSync, ThrowsOnBadDescriptor) { EXPECT_THROW(hl7::durable_sync(-1), std::system_error); }
