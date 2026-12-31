# hl7-engine

A fault-tolerant HL7 v2 interface engine in C++20. It receives HL7 v2 messages over MLLP/TCP, stores each one durably before acknowledging it, and (in later milestones) translates them to FHIR and delivers them with retries.

> **Status:** M0 done (MLLP receiver, see [docs/design/M0.md](docs/design/M0.md)). Next: M1, the full HL7 v2 parser (see [docs/design/M1.md](docs/design/M1.md)).
> Uses synthetic data only. Never point this at real patient data.

## Quick start

Requires CMake ≥ 3.25, Ninja, and a C++20 compiler. See [docs/setup.md](docs/setup.md).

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

Print every value in a message file (synthetic data only, since it shows the contents):

```bash
printf 'MSH|^~\\&|REGSYS|HOSP\rPID|1||1001||DOE^JANE\r' > message.hl7
./build/dev/hl7-print message.hl7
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

| Milestone | Goal | Done when |
|---|---|---|
| M0 | Receive messages, save them, then acknowledge | Done |
| M1 | Read any value in an HL7 v2 message | `hl7-print` shows every value in a sample message, and fuzzing finds no crash |
| M2 | Turn admissions (ADT) into FHIR patients and encounters | A message sent to the engine shows up as a patient in a HAPI FHIR server |
| M3 | Never lose a delivery | Killing the engine or the FHIR server at any point loses nothing and creates no duplicates |
| M4 | Replay saved messages | A chosen message or time range can be delivered again with one command |

The project is complete after M4. Possible extras, only if they turn out to be useful: metrics, lab results (ORU → Observation), async I/O.
