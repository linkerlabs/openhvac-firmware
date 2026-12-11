# Module Specification: Fault library and fault injection (test-only)

> `components/openhvac_fault_climate/`, `yaml/fault/hvac_fault.yaml`, `modules/diagnostics/fault_injector.*`.
> Tests: `test_fault_schedule`. Bench method: [`../guides/bench/fault_bench_runbook.md`](../guides/bench/fault_bench_runbook.md); results: [`../../checkpoint_safe.md`](../../checkpoint_safe.md).
> **Neither is part of a released image.**

## 1. Two separate tools

| Tool | Answers | Switch |
| :--- | :--- | :--- |
| **Fault climate** (`openhvac_fault_climate`) | "What does the platform do when the HVAC library hangs?" It replaces the real library with a slim climate that hangs on a schedule | a build from `yaml/fault/hvac_fault.yaml` (production: `HVAC_FAULT_PROFILES`) |
| **Fault injector** (`FaultInjector`) | "What does the OTA path do with a broken image?" Boot panic, task-watchdog freeze, DRAM starvation, scheduler peg, Wi-Fi blackout, repeated crash after commit | compile flag `OPENHVAC_FAULT_INJECTION`; compiled away otherwise |

The injector's six profiles are used by the rogue-image matrix of the OTA bench ([`ota_bench_cases.md`](ota_bench_cases.md), `openhvac-production/docs/rogue_firmware_and_ota_rollback_testing.md`).

## 2. The fault climate

`FaultMode` and its pure schedule are in `fault_schedule.h` (host tested). Uptime is milliseconds since boot, so a watchdog reset restarts every schedule: the faults are persistent.

| Mode | Behaviour | Proves |
| :--- | :--- | :--- |
| `HANG_EARLY` | `loop()` spins from 5 s | Safe Recovery is reached before the Wi-Fi proof; a serial flash is needed (it hangs inside the 30 s trial) |
| `HANG_LATE` | `loop()` spins from 180 s | the crash loop after the commit ends in Safe Recovery |
| `HANG_TIMER` | a `set_interval` callback spins from 5 s | the scheduler path (the `cn105` class) |
| `HANG_PERIODIC` | `loop()` spins from 600 s | the accepted residual gap: not caught |
| `CONTROL_PROBE` | never hangs; counts `control()` and writes a setpoint | what Home Assistant commands do to a disabled climate |

The climate takes the device name (`name: None`) like the real brands, so entity names match production.

## 3. Rules

1. Never release a fault image; the production profile list keeps them out of the channels.
2. Run them through the jig (serial flash for the early ones), never on a unit that controls a real air conditioner.
3. Keep the library slim: it exists to use no flash quota and reproduce one behaviour each.
