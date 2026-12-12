# 3. Boot, lifecycle and Safe Recovery

> **In one minute.** At every boot the lifecycle decides what kind of boot this is (new image on trial, committed, rolled back)
> and counts crash-class resets in RTC memory. Three in a row put the unit in **Safe Recovery**: the HVAC library is disabled
> with `mark_failed()`, Wi-Fi and OTA stay up, and the unit tells Home Assistant. It leaves only by a **requested restart**, a
> **power cycle** or a **new image**, never by itself.

## The lifecycle in one table

| State | Meaning | Left by |
| :--- | :--- | :--- |
| `BOOT_INIT` | before evaluation | first loop |
| `TRIAL_QUALIFYING` | a fresh OTA image on probation (30 s, up to 300 s without Wi-Fi) | commit, or a reset (bootloader rolls back) |
| `COMMITTED_STABLE` | the normal running state | a crash-class reset |
| `SAFE_RECOVERY` | three crash-class boots in a row | requested restart, power cycle, new image |
| `DEGRADED_OPERATION` | the hardware check reports not safe (power rail) | the hardware is safe again |
| `ROLLBACK_TRIGGERED` | the bootloader reverted to the previous slot | sticky for this boot |

Details, with the state diagram and the counter rules, in [`indepth/system_lifecycle_and_ota.md`](indepth/system_lifecycle_and_ota.md) (including the "Safe Recovery at a glance" table).

## How a crash is detected

- The **task watchdog** (5 s, panic) is the detector. A hung library blocks the loop, the watchdog fires, the reset reason is recorded.
- Crash-class reasons count: panic, interrupt and task watchdog, watchdog, CPU lock-up, unknown. A deliberate restart, a brownout and a power-on do **not** count.
- The counter lives in RTC memory (`RtcStateStore`) and is forgiven only after 5 minutes of uptime with proof that Wi-Fi worked, outside Safe Recovery. The library must never feed the watchdog.

## What Safe Recovery does and does not do

| | |
| :--- | :--- |
| Disabled | the HVAC library (its `setup()`, `loop()` and timers), the bus monitor, the diagnostic server |
| Still working | Wi-Fi, setup hotspot, OTA (a fixed image can be pushed), events to Home Assistant |
| Thermostat card | the climate entity shows "unknown", also after a command: nothing is being applied |
| Reported as | `safe_recovery_entered` with `hvac_disabled: true`; console `[OPENHVAC:RECOVERY]` |
| Accepted gap | an intermittent hang that never reaches three in a row is not caught (owner decision, 2026-12-11) |

## Evidence

The fail-safe was proven on the bench board through the factory jig with a slim purpose-built fault library: early, late and
timer hangs, OTA rescue, requested-restart re-arm and power cycle all pass; see [`../checkpoint_safe.md`](../checkpoint_safe.md) for
the walkthrough and results, and [`guides/bench/fault_bench_runbook.md`](guides/bench/fault_bench_runbook.md) to repeat them.

## Open items

Windowed crash counting, naming the component that hung, and retiring the legacy `safe_recovery_cleared` event are recorded in
[chapter 10](10-quality-and-open-items.md).

---

**Back:** [2. Architecture](02-architecture.md)  ·  **Next:** [4. Updates and rollback](04-updates-and-rollback.md)  ·  [Map](README.md)
