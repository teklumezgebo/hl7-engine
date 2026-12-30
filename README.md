# hl7-engine

A fault-tolerant HL7 v2 interface engine in C++20. It receives HL7 v2 messages over MLLP/TCP, stores each one durably before acknowledging it, and (in later milestones) translates them to FHIR and delivers them with retries.

> **Status:** M0 done (MLLP receiver, see [docs/design/M0.md](docs/design/M0.md)). Next: M1, the full HL7 v2 parser (see [docs/design/M1.md](docs/design/M1.md)).
> Uses synthetic data only. Never point this at real patient data.

## Quick start

Requires CMake ≥ 3.25, Ninja, and a C++20 compiler. First time? See [docs/setup.md](docs/setup.md).

```bash
cmake --preset dev          # configure (Debug + ASan/UBSan)
cmake --build --preset dev  # build
ctest --preset dev          # run tests
```

Run the server, then send it a message from another terminal:

```bash
./build/dev/hl7-engine --listen 0.0.0.0:2575 --journal ./data/journal.jsonl
scripts/send.sh localhost 2575   # sends a sample ADT^A01, prints the ACK
```

## Layout

| Path | What |
|---|---|
| `include/hl7engine/` | Public headers |
| `src/` | Implementation and `main.cpp` |
| `tests/` | GoogleTest unit and integration tests |
| `fuzz/` | libFuzzer targets (`cmake --preset fuzz`) |
| `docs/design/` | Design docs, one per milestone |

## Roadmap

| Milestone | Goal |
|---|---|
| M0 | MLLP listener, MSH parsing, durable journal, ACK |
| M1 | Full HL7 v2 parser, fuzzed |
| M2 | Crash-tested durability, async I/O |
| M3 | ADT → FHIR Patient/Encounter into HAPI FHIR |
| M4 | Retries, dead-letter queue, idempotency, per-patient ordering |
| M5 | Metrics, replay, ORU → Observation |
