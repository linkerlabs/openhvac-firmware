# Module Specification: Core wiring (OpenHVACCore, commands, boot reporting, health)

> `components/openhvac_core/openhvac_core.{h,cpp}`, `modules/commands/`, `modules/lifecycle/boot_reporter.*`,
> `modules/platform_snapshot.h`, `modules/utils/{system_health,health_pacer,loop_profile}.h`.
> Tests: `test_boot_reporter`, `test_platform_snapshot`, `test_system_lifecycle` (loop profile), `test_board_descriptor`.

## 1. Role

`OpenHVACCore` is the only ESPHome component of the platform. It owns the domain modules, binds the ports between them and
forwards ESPHome's `setup()` and `loop()`; behaviour lives in the modules, so each can be host tested with fakes.

| Piece | Responsibility |
| :--- | :--- |
| `OpenHVACCore` | order of `setup()` and `loop()` ([`architecture_overview.md`](architecture_overview.md) §2), service registration, `mark_failed()` of the HVAC library in Safe Recovery |
| `CoreCommands` | service handlers that touch several modules: `rollback_boot_slot`, `complete_setup`, `factory_reset`. State only through `Ports`, so tests inject fakes |
| `BootReporter` | what this boot is and what Home Assistant and the console are told: firmware history stamp, boot verdicts, `device_boot`, `[OPENHVAC:SLOTS]`, recipe clean-up of a committed brand switch |
| `PlatformSnapshot` | a plain value copy of every domain's state (lifecycle, power, bus, health) for telemetry and banners |
| `LoopProfile` | duration of one main-loop pass, the peak after boot settles, the windowed stats; owned by the core and handed to the lifecycle as boot evidence |
| `SystemHealth`, `HealthPacer` | windowed heap, stack and loop metrics; the pacing of the periodic health block on the console |

## 2. Rules

- The core adds no policy. If a decision needs a test, it belongs in a module with a `Ports` struct.
- A module never calls another module; the core passes values and callbacks.
- Everything in `loop()` runs on ESPHome's single `loopTask`: nothing may block, and the watchdog must never be fed on a library's behalf.
- `LoopProfile` is ticked first in the loop and its peak passed to `SystemLifecycle::loop(..., max_loop_ms)`; the lifecycle keeps no profile of its own (split on 2026-12-11).

## 3. Services

The service list with arguments and answers is in [`ha_interface_reference.md`](ha_interface_reference.md); the factory-reset plan in [`setup_state_wp_setup1.md`](setup_state_wp_setup1.md); the slot swap in [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md).
