# 2. Architecture: how the pieces fit

> **In one minute.** `openhvac_core` is a mediator: one ESPHome component that owns a set of small domain modules (identity,
> power, lifecycle, bus monitor, telemetry, events, setup) and wires them together at boot. Domains do not call each other; they
> exchange plain values and callbacks through the core. The HVAC library is a sibling component the core can switch off.

## The shape

```mermaid
flowchart TB
    subgraph esphome["ESPHome (loopTask)"]
        wifi["wifi / api / ota"]
        lib["HVAC library climate<br/>(cn105, ac_hi, ...)"]
        core["openhvac_core"]
    end
    subgraph domains["modules/ (one spec each)"]
        id["hardware identity"] --- pw["power"]
        lc["lifecycle"] --- bus["bus monitor"]
        tel["telemetry"] --- ev["events"]
        su["setup"]
    end
    core --> domains
    core -. "mark_failed() in Safe Recovery" .-> lib
    core --> wifi
```

- **One task.** ESPHome runs every component in a single `loopTask`; the core and the library are siblings in that loop. A library that blocks blocks everything, which is why the task watchdog stays on as the detector and why the core must never feed it on the library's behalf (chapter 3).
- **Boot and loop order** are fixed and documented in [`indepth/architecture_overview.md`](indepth/architecture_overview.md) §2, with the eleven invariants every change must keep.
- **Composition.** A build is board + brand + services YAML merged by `toolchain/composer.py`; one binary serves every board revision because the unit detects its revision at boot ([`reference/firmware.md`](reference/firmware.md) §1).

## Where to read next, by domain

| Domain | Spec |
| :--- | :--- |
| Identity and provisioning | [`indepth/hardware_identity_and_provisioning.md`](indepth/hardware_identity_and_provisioning.md) |
| Power rail | [`indepth/power_monitoring.md`](indepth/power_monitoring.md) |
| Lifecycle and OTA | [`indepth/system_lifecycle_and_ota.md`](indepth/system_lifecycle_and_ota.md) |
| Bus monitor and recipes | [`indepth/hvac_bus_monitor_and_recipes.md`](indepth/hvac_bus_monitor_and_recipes.md) |
| UART sandbox | [`indepth/uart_sandbox.md`](indepth/uart_sandbox.md) |
| Telemetry and diagnostics | [`indepth/telemetry_and_diagnostics.md`](indepth/telemetry_and_diagnostics.md) |
| Events and the status LED | [`indepth/events_and_status_led.md`](indepth/events_and_status_led.md) |
| Core wiring, services, boot reporting | [`indepth/core_wiring_and_commands.md`](indepth/core_wiring_and_commands.md) |
| Security (OTA lock, diagnostic port, hotspot) | [`indepth/security_and_ota_lock.md`](indepth/security_and_ota_lock.md) |
| Setup state and hotspot | [`indepth/setup_state_wp_setup1.md`](indepth/setup_state_wp_setup1.md), [`indepth/captive_portal.md`](indepth/captive_portal.md) |

Network ports and what listens on each are in [`reference/firmware.md`](reference/firmware.md) §2; flash, NVS, eFuse and RTC in [`indepth/storage_and_partitions.md`](indepth/storage_and_partitions.md).

---

**Back:** [1. Overview](01-overview.md)  ·  **Next:** [3. Boot, lifecycle and Safe Recovery](03-boot-lifecycle-and-safe-recovery.md)  ·  [Map](README.md)
