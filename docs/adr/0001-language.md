# ADR-0001: Implementation language

- **Status:** Accepted
- **Date:** 2026-12-20

## Context

The engine needs TCP networking, careful byte-level parsing of untrusted input, durable file I/O, and fuzzing support. The author's career target is medical devices and systems programming.

## Options

| Option | For | Against |
|---|---|---|
| **C++20** | Industry standard for medical devices; best-in-class sanitizers and libFuzzer; teaches RAII, memory, and OS interfaces directly | Memory-safety bugs are possible; CMake and dependency setup takes time |
| Rust | Memory safety enforced by the compiler; cargo-fuzz | Few entry-level healthcare/device jobs; learning the borrow checker on top of systems concepts |
| Go | Fastest to ship; simple concurrency | Hides the systems layer; less relevant to device roles |

## Decision

C++20, built with CMake. Dependencies: GoogleTest and nlohmann/json, both through `FetchContent`.

## Consequences

- Every build in development and CI runs ASan + UBSan, to make up for the lack of compiler-enforced memory safety.
- Every parser gets a libFuzzer target.
- M0 uses blocking POSIX sockets with one thread per connection to keep setup cost low; Asio is planned for M2.
- POSIX-only (macOS + Linux). Windows is not a goal.
