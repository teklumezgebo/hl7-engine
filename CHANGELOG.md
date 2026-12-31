# Changelog

All notable changes to this project are documented here.
Format: [Keep a Changelog](https://keepachangelog.com/en/1.1.0/). Versioning: [SemVer](https://semver.org/).

## [Unreleased]

### Added
- Repository skeleton: CMake build, presets, CI, sanitizers, GoogleTest, fuzz target scaffold.
- MLLP frame decoder that handles split and batched reads, and recovers after bad frames.
- MSH parser that reads the delimiters from each message.
- ACK builder: `AA` for saved messages, `AR` for unreadable ones.
- Durable journal in JSON Lines format. Messages are on disk before they are accepted, and a line torn by a crash is repaired on startup.
- TCP server with one thread per connection, an idle timeout, and flags for the address, journal, message size and timeout.
- Logs without message contents, with limits so a sender can't flood them.
- HL7 v2 message parser: reads any value by its HL7 name, such as `PID-5.1`, decodes escape sequences, and reports lines it can't use.
- `hl7-print FILE` prints every value in a message.
- Fuzz target for the message parser. The fuzzer now also sees which engine code its input reaches.
- `durable_sync()` with macOS `F_FULLFSYNC` / Linux `fsync`.
