# OpenHVAC Firmware: the documentation

> The book of this repository. Read chapters 1 to 10 front to back for the story of one unit, or jump to a reading path. Each
> chapter opens with a one-minute summary and links to the module specs that hold the detail. `python scripts/check_docs.py` checks links, paths, stale names and orphans.

## The chapters

| | Chapter | Question it answers |
| :-: | :--- | :--- |
| 1 | [Overview](01-overview.md) | What is this, what are the rules it is held to, how do the repositories fit? |
| 2 | [Architecture](02-architecture.md) | How are `openhvac_core`, the HVAC library and ESPHome arranged? |
| 3 | [Boot, lifecycle and Safe Recovery](03-boot-lifecycle-and-safe-recovery.md) | What happens at boot, and what protects the unit from a crashing library? |
| 4 | [Updates and rollback](04-updates-and-rollback.md) | How is a new image installed, proven and reverted? |
| 5 | [Security and the setup hotspot](05-security-and-setup.md) | Keys, encrypted channels, identity, and how a unit is rescued without a router |
| 6 | [The Home Assistant contract](06-home-assistant-contract.md) | What does the board tell Home Assistant, and how is it named? |
| 7 | [Hardware and factory](07-hardware-and-factory.md) | Pins, power, identity, and where the private factory docs are |
| 8 | [Brands, recipes and libraries](08-brands-and-recipes.md) | How a brand is added and how libraries are wrapped |
| 9 | [Build, test and bench](09-build-test-and-bench.md) | How to build, test and prove behaviour on a real board |
| 10 | [Quality and open items](10-quality-and-open-items.md) | What is wrong, decided but not built, or waiting on others |

## How the folder is organised

| Folder | Holds | Rule |
| :--- | :--- | :--- |
| `docs/` (this level) | The book: chapters `01` to `10` and this map | the current truth, one story |
| [`guides/`](guides/) | How to do things: [development](guides/development.md), [toolchain](guides/toolchain.md), [adding a brand](guides/adding-brands.md), [flashing](guides/flashing.md), [DIY unit](guides/diy-guide.md), [troubleshooting](guides/troubleshooting.md), and [`bench/`](guides/bench/) (runbook and the jig tools) | task-oriented, steps you follow |
| [`reference/`](reference/) | Facts to look up: [firmware overview and ports](reference/firmware.md), [hardware](reference/hardware.md), [console output](reference/console_reference.md), [resource budget](reference/resource_budget.md), [versioning](reference/versioning-philosophy.md), upstream issue drafts | dated numbers, re-measure rather than edit |
| [`indepth/`](indepth/) | One specification per domain | the reference the chapters link to; describes the code as it is |
| [`notes/`](notes/) | Hand-offs, plans, spikes, the checkpoint history | how a decision was reached, never the current truth |
| [`checkpoints/`](checkpoints/README.md) | Dated snapshots of design discussions and work stages | open items and proposals, never the current truth |
| `images/` | Pictures used by the guides | |
| `mockups/`, `small_logo.svg` | Portal preview and logo that `update_svg` uses | do not move without changing the tool |

Outside `docs/`: [`../checkpoint.md`](../checkpoint.md) (where the project stands and what is left) and
[`../checkpoint_safe.md`](../checkpoint_safe.md) (the fail-safe walkthrough and board results).

## Reading paths

| If you are... | Read in this order |
| :--- | :--- |
| **New to the project** | [`reference/firmware.md`](reference/firmware.md) → [`indepth/architecture_overview.md`](indepth/architecture_overview.md) → [`reference/hardware.md`](reference/hardware.md) → [`guides/development.md`](guides/development.md) |
| **Changing C++ firmware** | [`indepth/architecture_overview.md`](indepth/architecture_overview.md) → the module spec for your domain (chapter table below) → [`indepth/unit_testing_guide.md`](indepth/unit_testing_guide.md) → [`indepth/architecture_audit_status.md`](indepth/architecture_audit_status.md) |
| **Adding an HVAC brand** | [`guides/adding-brands.md`](guides/adding-brands.md) → [`indepth/uart_sandbox.md`](indepth/uart_sandbox.md) → [`indepth/hvac_bus_monitor_and_recipes.md`](indepth/hvac_bus_monitor_and_recipes.md) → [compatibility matrix](https://github.com/LinkerLabs/openhvac/blob/main/docs/compatibility.md) |
| **Integrating Home Assistant** | [`indepth/ha_interface_reference.md`](indepth/ha_interface_reference.md) → [`indepth/events_and_status_led.md`](indepth/events_and_status_led.md) → [`indepth/telemetry_and_diagnostics.md`](indepth/telemetry_and_diagnostics.md) |
| **Debugging a device** | [`indepth/telemetry_and_diagnostics.md`](indepth/telemetry_and_diagnostics.md) (TCP 8888 stream) → [`indepth/system_lifecycle_and_ota.md`](indepth/system_lifecycle_and_ota.md) (boots, rollbacks) → [`indepth/power_monitoring.md`](indepth/power_monitoring.md) |
| **Manufacturing / releasing** | `README.md` → `openhvac-production/docs/manufacturing.md` (private repository) → [`indepth/storage_and_partitions.md`](indepth/storage_and_partitions.md) → [`reference/versioning-philosophy.md`](reference/versioning-philosophy.md) |
| **Building a DIY unit** | [`guides/diy-guide.md`](guides/diy-guide.md) → [`reference/hardware.md`](reference/hardware.md) |
| **Auditing quality** | [`indepth/architecture_audit_status.md`](indepth/architecture_audit_status.md) → [`indepth/unit_testing_guide.md`](indepth/unit_testing_guide.md) |

## Module specifications (`indepth/`)

| # | Document | Code | Tests |
| :---: | :--- | :--- | :--- |
| B1 | [`hardware_identity_and_provisioning.md`](indepth/hardware_identity_and_provisioning.md) | `modules/hardware/` (identity, factory data, guard, calibration, descriptor, HAL) | `test_factory_structs`, `test_factory_calibration` |
| B2 | [`power_monitoring.md`](indepth/power_monitoring.md) | `modules/power/` | `test_power_monitor` |
| B3 | [`system_lifecycle_and_ota.md`](indepth/system_lifecycle_and_ota.md) | `modules/lifecycle/` | `test_system_lifecycle`, `test_ota_rollback`, `test_ota_multi_boot`, `test_system_evaluator` |
| B4 | [`hvac_bus_monitor_and_recipes.md`](indepth/hvac_bus_monitor_and_recipes.md) | `modules/hvac/bus_monitor`, `hvac_config` | `test_bus_monitor`, `test_hvac_config` |
| B5 | [`uart_sandbox.md`](indepth/uart_sandbox.md) | `modules/hvac/uart_sandbox` | `test_uart_sandbox` |
| B6 | [`telemetry_and_diagnostics.md`](indepth/telemetry_and_diagnostics.md) | `modules/telemetry/` | `test_diag_orchestrator`, `test_flight_log_buffer`, `test_diagnostic_tag_filter`, `test_telemetry_dispatcher` |
| B7 | [`events_and_status_led.md`](indepth/events_and_status_led.md) | `modules/events/`, `status_led_manager` | `test_event_dispatcher`, `test_status_led` |
| B8 | [`captive_portal.md`](indepth/captive_portal.md) | `components/captive_portal/` | `test_captive_portal` |
| B9 | [`security_and_ota_lock.md`](indepth/security_and_ota_lock.md) | `modules/security/`, `modules/setup/setup_hotspot.*` | `test_ota_lock`, `test_ap_password`, `test_setup_ap_name` |
| B10 | [`core_wiring_and_commands.md`](indepth/core_wiring_and_commands.md) | `openhvac_core.*`, `modules/commands/`, `boot_reporter`, `platform_snapshot`, `loop_profile` | `test_boot_reporter`, `test_platform_snapshot` |
| B11 | [`fault_library_and_injection.md`](indepth/fault_library_and_injection.md) | `components/openhvac_fault_climate/`, `modules/diagnostics/` | `test_fault_schedule` |
| B12 | [`setup_state.md`](indepth/setup_state.md) | `modules/setup/setup_state.*` | `test_setup_state`, `test_core_commands` |

| Reference | What it answers |
| :--- | :--- |
| [`indepth/architecture_overview.md`](indepth/architecture_overview.md) | Mediator design, boot and loop order, domain map, invariants |
| [`indepth/ha_interface_reference.md`](indepth/ha_interface_reference.md) | Services, telemetry fields, events, entities, YAML options |
| [`indepth/storage_and_partitions.md`](indepth/storage_and_partitions.md) | Flash map, eFuse, NVS, RTC, factory block, what survives what |
| [`indepth/device_authenticity_v2.md`](indepth/device_authenticity_v2.md) | MAC-bound factory signature, shared with the jig and Home Assistant |
| [`indepth/diag_encryption_spec.md`](indepth/diag_encryption_spec.md) | Encryption of the diagnostic stream on TCP 8888 |
| [`indepth/ota_bench_cases.md`](indepth/ota_bench_cases.md) | OTA bench cases and what each must produce |
| [`indepth/unit_testing_guide.md`](indepth/unit_testing_guide.md) | How testing works and how to add a test |
| [`indepth/architecture_audit_status.md`](indepth/architecture_audit_status.md) | Open code-level findings |

## Guides, reference and elsewhere

| Document | What it answers |
| :--- | :--- |
| [`reference/firmware.md`](reference/firmware.md), [`reference/hardware.md`](reference/hardware.md) | One-page system overview; pinout, level shifting, revisions |
| [`guides/development.md`](guides/development.md), [`guides/toolchain.md`](guides/toolchain.md) | Repository layout, `build.py`, contributor rules |
| [`guides/adding-brands.md`](guides/adding-brands.md), [compatibility matrix](https://github.com/LinkerLabs/openhvac/blob/main/docs/compatibility.md) | A new brand; which units and wiring are supported |
| [`guides/diy-guide.md`](guides/diy-guide.md), [`guides/flashing.md`](guides/flashing.md), [`guides/troubleshooting.md`](guides/troubleshooting.md) | Build, flash and debug a unit |
| [`guides/bench/fault_bench_runbook.md`](guides/bench/fault_bench_runbook.md) | Prove the fail-safe on the bench board |
| [`reference/console_reference.md`](reference/console_reference.md), [`reference/resource_budget.md`](reference/resource_budget.md), [`reference/versioning-philosophy.md`](reference/versioning-philosophy.md) | Console output, memory numbers, version rules |
| [`reference/upstream_cn105_uart0_collision.md`](reference/upstream_cn105_uart0_collision.md) | Background of the UART sandbox |
| [`mockups/captive_portal_preview.html`](mockups/captive_portal_preview.html) | Preview of the portal page |
| `openhvac-production/docs/releasing.md`, `openhvac-production/docs/manufacturing.md` | Release and factory flow (private repository) |
| [`notes`](notes) | Hand-offs, plans and spikes ([climate unavailable](notes/climate_unavailable_handoff.md), [device naming](notes/device_naming_handoff.md), [diag encryption](notes/diag_encryption_handoff.md), [HA event requests](notes/ha_integration_event_requests.md), [encryption spike](notes/encryption_spike_spec.md), [bench WP-ID-1b](notes/handoff_bench_wp_id1b.md)): how a decision was reached, not the current truth |
| [`notes/handoff_no_port_labels.md`](notes/handoff_no_port_labels.md) | Ports belong to the compatibility matrix, not the catalog: what HA and the jig still have to change |
| [`notes/handoff_release_notes.md`](notes/handoff_release_notes.md) | The release notes users see: one file per brand and version in `data/release_notes/` |
| [`notes/handoff_hw_flags_conflict.md`](notes/handoff_hw_flags_conflict.md) | The `hw_flags_conflict` telemetry key: what Home Assistant still has to change |

## Find it fast

| I want to know... | Go to |
| :--- | :--- |
| Why the device booted into Safe Recovery / rolled back | [`indepth/system_lifecycle_and_ota.md`](indepth/system_lifecycle_and_ota.md) §2.2, §3.2 |
| What a telemetry field or event means | [`indepth/ha_interface_reference.md`](indepth/ha_interface_reference.md) §2, §3 |
| Why the diagnostic stream drops or reorders text | [`indepth/telemetry_and_diagnostics.md`](indepth/telemetry_and_diagnostics.md) §2.2, §2.3 |
| What each LED pattern means | [`indepth/events_and_status_led.md`](indepth/events_and_status_led.md) §2.4 |
| What each bus state means and its thresholds | [`indepth/hvac_bus_monitor_and_recipes.md`](indepth/hvac_bus_monitor_and_recipes.md) §2.2 |
| Which UART/pins and who may touch them | [`indepth/uart_sandbox.md`](indepth/uart_sandbox.md) §1.1, §2.1 |
| Flash addresses, NVS keys, what survives a reset | [`indepth/storage_and_partitions.md`](indepth/storage_and_partitions.md) §1, §2 |
| How the board is identified and what blocks boot | [`indepth/hardware_identity_and_provisioning.md`](indepth/hardware_identity_and_provisioning.md) §2.2, §3.2 |
| Thresholds (30 s probation, 250 mV sag, 5 s silence, ...) | The §2/§3 tables of the relevant spec; OTA constants in `openhvac_config.h` |
| How to run and write tests | [`indepth/unit_testing_guide.md`](indepth/unit_testing_guide.md) |
| What is known to be wrong or unfinished | [chapter 10](10-quality-and-open-items.md), [`indepth/architecture_audit_status.md`](indepth/architecture_audit_status.md) |
| Rules for contributors | [`guides/development.md`](guides/development.md) |

## Keeping the docs honest

1. A change that moves behaviour updates its spec in the same commit. Claims name the function, constant or file they come from.
2. No plans in the spec set. A plan lives in `notes/` or `checkpoints/`; when it is built, the spec describes the result.
3. An open problem is one line in the findings register or in chapter 10, and is removed when fixed.
4. History belongs to git, not to the specs.
5. Run `python scripts/check_docs.py` (links, paths, stale names, orphans).

## Glossary

| Term | Meaning |
| :--- | :--- |
| **Rainbow Table** | The compiled, read-only array of known board revisions (`HARDWARE_VARIANTS`) with their pins, divider and voltage limits |
| **factory_data** | The signed 96-byte identity block at `0x3FF000`; the normal production identity source (eFuse is optional and wins when valid) |
| **Unprovisioned** | Neither eFuse nor `factory_data` valid; the firmware halts |
| **Trial / probation** | The first 30 s (extended to 300 s without Wi-Fi) of a newly installed OTA image, before it is committed |
| **Committed / sealed** | The image passed qualification and was marked valid; rollback no longer applies |
| **Safe Recovery** | Mode entered after 3 crash-class reboots in a row on a committed image: the HVAC library is disabled, bus and diag server skipped, Wi-Fi and OTA stay up. Ends only by a requested restart, a power cycle or a new image |
| **Unstable reboot** | A crash-class reset (panic, watchdog, CPU lock-up, unknown). The count is forgiven after 5 minutes of stable runtime |
| **Recipe** | The 32-byte NVS record describing a unit's UART parameters and polarity |
| **Setup state** | The advisory onboarding flag (NVS `ohv_setup/done`): `virgin` until Home Assistant calls `complete_setup`, then `configured`. Never gates the HVAC driver. `factory_reset` (scope `setup` or `full`) returns the unit to `virgin` |
| **Sandbox** | The linker-level wrappers that redirect or block third-party UART and GPIO calls |
| **Semaphore (replay)** | The gate that keeps live output off the diagnostic stream while the boot log replays |
| **Slice** | One bounded JSON telemetry response (`static`, `live`, `ota`, `power`, `bus`, `system`) |
| **Latched event** | A boot-time event held until Home Assistant is connected, then sent once |
| **Debounced event** | A recurring event sent immediately on change, then rate-limited with a settled trailing update |
| **SIL** | Software-in-the-loop: the host-native C++ test build |
