#pragma once

namespace hl7 {

// Forces everything written to `fd` onto stable storage. Throws std::system_error on failure.
// On macOS, fsync() only hands data to the drive, which may still cache it; F_FULLFSYNC
// makes the drive flush. On Linux, fdatasync() is enough.
void durable_sync(int fd);

}  // namespace hl7
