#pragma once

namespace hl7 {

// Forces everything written to `fd` (a file or a folder) onto stable storage.
// Throws std::system_error on failure.
// On macOS, fsync() only hands data to the drive, which may still cache it; F_FULLFSYNC
// makes the drive flush. On Linux, fsync() is enough. fdatasync() is not: it may skip a
// folder's new entries.
void durable_sync(int fd);

}  // namespace hl7
