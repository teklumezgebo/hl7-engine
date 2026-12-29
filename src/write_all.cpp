#include "hl7engine/write_all.hpp"

#include <unistd.h>

#include <cerrno>
#include <system_error>

namespace hl7 {

void write_all(int fd, std::string_view data) {
  while (!data.empty()) {
    const ssize_t written = ::write(fd, data.data(), data.size());
    if (written == -1) {
      if (errno == EINTR) {
        continue;  // interrupted by a signal before writing anything
      }
      throw std::system_error(errno, std::generic_category(), "write");
    }
    data.remove_prefix(static_cast<std::size_t>(written));
  }
}

}  // namespace hl7
