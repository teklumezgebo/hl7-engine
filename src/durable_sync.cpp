#include "hl7engine/durable_sync.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <system_error>

namespace hl7 {

void durable_sync(int fd) {
#ifdef __APPLE__
  const int rc = ::fcntl(fd, F_FULLFSYNC);
#else
  const int rc = ::fdatasync(fd);
#endif
  if (rc == -1) {
    throw std::system_error(errno, std::generic_category(), "durable_sync");
  }
}

}  // namespace hl7
