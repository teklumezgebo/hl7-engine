#pragma once

#include <string_view>

namespace hl7 {

// Writes all of `data` to `fd` (a file or a socket). write() may accept only part of it.
// Throws std::system_error on failure; some of the data may already have been written.
void write_all(int fd, std::string_view data);

}  // namespace hl7
