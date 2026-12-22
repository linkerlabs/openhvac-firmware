# Unit Testing Guide

> How the firmware is tested without hardware, how to add a test, and the design rules that make code testable.
> Not covered by host tests: `ProvisioningGuard`, `TelemetryStreamer`, the lwIP socket layer, the Noise adapter and the Docker execution layer.

---

## 1. Principle: Test the Decision, Not the Silicon

Flashing and observing takes minutes per iteration and cannot reach rare states (a crash on the third boot of a trial
image, a socket whose send window is full). So behavior is split into:

- a **functional core**: pure functions and small classes that take inputs and return decisions (`evaluate_boot_qualification`,
  `evaluate_lifecycle_state`, `compute_divider_ratio_milli`, `DiagnosticTagFilter::matches`, `DiagOrchestrator` phases);
- a **thin imperative shell** that calls ESP-IDF and does I/O (`esp_ota_*`, sockets, GPIO).

Tests drive the core on the development machine in well under a second. Hardware is reserved for what only hardware
can show (timing, RF, real flash), using LinkerLabs' bench procedures ([How we test](https://github.com/LinkerLabs/openhvac/blob/main/docs/testing.md)).

### Rules of thumb

1. **Pure function first.** If a rule can be written as `f(inputs) -> verdict`, write it that way and test it directly.
2. **No test hooks in production code.** No `#ifdef UNIT_TEST`. Seams are interfaces, injected callbacks
   (`EventDispatcher::set_event_sink`) or link-time stubs under `tests/cpp/stubs/`.
3. **Do not fake the OS.** Do not mock FreeRTOS. If a function needs a kernel, split the decision from the call.
4. **Constants come from config.** Tests reference `ota_constants::PROBATION_MS`, not a copy of `30000`.
5. **A test asserts the specification**, not the current implementation. If the spec is "3 unstable reboots enter Safe
   Recovery", assert that, not the internal counter's value after N calls.
6. **Prefer real flows over poking internals.** The diag-orchestrator tests connect a client, post frames and tick `loop()`
   instead of writing private fields.

---

## 2. Layout and Runner

```text
tests/
├── test_*.py                      # Python toolchain tests (unittest, 169 tests)
└── cpp/                           # Host C++ tests (525 cases)
    ├── framework/test_framework.h # single-header runner
    ├── stubs/                     # link-time stand-ins for ESPHome and IDF headers
    │   ├── esphome/core/{component.h,hal.h,log.h}   # component base, virtual clock, log macros
    │   ├── esp_system.h
    │   ├── diag_server.h
    │   ├── diag_server_mock.{h,cpp}     # scriptable socket mock
    ├── test_helpers.h, mock_json.h
    ├── test_main.cpp              # entry point
    └── test_<module>.cpp
toolchain/test_runner_cpp.py       # builds and runs the C++ suite
```

Framework macros: `TEST_CASE(name)` (self-registering), `CHECK(expr)`, `CHECK_FALSE(expr)`, `CHECK_EQ(a, b)`,
`CHECK_NE(a, b)`. `CHECK_*` log the failure with both values (enums are printed numerically) and continue the test.

The runner compiles every listed source with `-std=c++17 -Wall -Wextra -DOPENHVAC_ENABLE_FLIGHT_LOG=1`. It uses a local
`g++` or `clang++` if present, otherwise it runs the same command inside the pinned ESPHome Docker image, so Windows
machines without a compiler still work.

---

## 3. Running

```bash
python build.py --test     # Python tests, then the C++ suite (Docker if no local compiler)
python -m unittest discover tests                # Python tests only
python -m toolchain.test_runner_cpp              # C++ tests only
```

On Windows, if the packaging step fails printing non-ASCII characters, set `PYTHONUTF8=1`.

A green run ends with `Total Tests: N / Passed: N / Failed: 0`. Failure details go to stderr; if only the exit code
shows, re-run the C++ step directly to see the assertion text.

---

## 4. Adding a Test

1. Create `tests/cpp/test_<module>.cpp`:

   ```cpp
   #include "framework/test_framework.h"
   #include "modules/power/dc_signal_filter.h"

   using namespace esphome::openhvac_core;

   TEST_CASE(dc_filter_first_sample_seeds_without_lag) {
     DcSignalFilter filter(0.25f);
     CHECK_FALSE(filter.is_initialized());
     filter.update(3.0f);
     CHECK(filter.is_initialized());
     CHECK(std::abs(filter.get() - 3.0f) < 0.001f);
   }
   ```

2. **Register the files in `toolchain/test_runner_cpp.py` (`get_test_sources`)**: add the test file *and* every production `.cpp` it needs.
   The list is explicit; a new file that is not listed is silently not built.
3. Run `python build.py --test`.
4. If the production code needs a socket, flash or kernel call, extend a stub in `tests/cpp/stubs/` (see
   `diag_server_mock.h` for scripted behavior: partial accepts, a full window, a fatal error, byte and watchdog counters)
   rather than adding hooks to the production class.

### Writing seams

| Need | Seam |
| :--- | :--- |
| Time | pass `now` into the function; the stub `hal.h` provides a virtual clock |
| Hardware access | `openhvac_hal.h` (host build returns fixed values) |
| Output sink | callback or small interface (`EventDispatcher::EventSink`, `BannerEmitter`) |
| Flash / partitions | split the pure parse/validate function from the `esp_partition_read` wrapper (`is_factory_block_valid`) |
| Private state needed by a test | prefer a real flow; as a last resort a stub may `#define private public` before including the header (as `diag_server_mock.cpp` does for the socket fd) |

---

## 5. What Belongs in Which Test Type

| Layer | Examples | Where |
| :--- | :--- | :--- |
| Pure logic and math | qualification gates, divider math, tag filter, JSON writer | host C++ tests (fast, exhaustive) |
| Stateful modules with injected I/O | `DiagOrchestrator`, `EventDispatcher`, `BusMonitor` FSM | host C++ tests with mocks |
| Toolchain and release logic | composer, versioning, manifests, factory data bytes | Python unit tests |
| Compile and link correctness | ESP-IDF build, `--wrap` symbols, `static_assert`s, macro collisions | `python build.py --brand mitsubishi` (Docker build) |
| Physical behavior | RF dip, UART levels, real OTA rollback timing | bench: [How we test](https://github.com/LinkerLabs/openhvac/blob/main/docs/testing.md) |

The ESP build matters even for host-tested code: it caught a macro collision (`HEX`) that no host test could, so run it
before reporting a change as done.

---

## 6. Review Checklist for New or Changed Logic

- [ ] The rule is expressed as a pure function or a state machine with injectable inputs.
- [ ] Boundary values are tested (`==` threshold, `threshold - 1`, `threshold + 1`) using the named constants.
- [ ] Failure and abort paths are tested (full socket window, fatal error, invalid block, missing partition).
- [ ] Reset and reconnect paths are tested (state fully reinitialized).
- [ ] The test file and sources are registered in `get_test_sources`.
- [ ] The Docker ESP build of the Mitsubishi target compiles.
- [ ] The affected spec in `docs/indepth/` and the coverage matrix row are updated.
