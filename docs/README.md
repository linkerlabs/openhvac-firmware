# OpenHVAC Documentation Index

> The map of every document in this repository: what each chapter covers, where to find an answer fast, which code and
> tests it belongs to, and an honest audit of what is still missing. Start here.
>
> **Verified against:** commit `331e966` plus the working tree of 2026-11-26 (158 C++ and 59 Python tests passing; the
> Mitsubishi build compiles in Docker). Spec rules live in [`indepth/MODULE_TEMPLATE.md`](indepth/MODULE_TEMPLATE.md).

---

## 1. Reading Paths

| If you are... | Read in this order |
| :--- | :--- |
| **New to the project** | [`firmware.md`](firmware.md) → [`indepth/architecture_overview.md`](indepth/architecture_overview.md) → [`hardware.md`](hardware.md) → [`development.md`](development.md) |
| **Changing C++ firmware** | [`indepth/architecture_overview.md`](indepth/architecture_overview.md) → the module spec for your domain (chapter table below) → [`indepth/unit_testing_guide.md`](indepth/unit_testing_guide.md) → [`indepth/architecture_audit_status.md`](indepth/architecture_audit_status.md) |
| **Adding an HVAC brand** | [`adding-brands.md`](adding-brands.md) → [`indepth/uart_sandbox.md`](indepth/uart_sandbox.md) → [`indepth/hvac_bus_monitor_and_recipes.md`](indepth/hvac_bus_monitor_and_recipes.md) → [`compatibility-matrix.md`](compatibility-matrix.md) |
| **Integrating Home Assistant** | [`indepth/ha_interface_reference.md`](indepth/ha_interface_reference.md) → [`indepth/events_and_status_led.md`](indepth/events_and_status_led.md) → [`indepth/telemetry_and_diagnostics.md`](indepth/telemetry_and_diagnostics.md) |
| **Debugging a device** | [`indepth/telemetry_and_diagnostics.md`](indepth/telemetry_and_diagnostics.md) (TCP 8888 stream) → [`indepth/system_lifecycle_and_ota.md`](indepth/system_lifecycle_and_ota.md) (boots, rollbacks) → [`indepth/power_monitoring.md`](indepth/power_monitoring.md) |
| **Manufacturing / releasing** | [`../production/README.md`](../production/README.md) → [`../production/docs/manufacturing.md`](../production/docs/manufacturing.md) → [`indepth/storage_and_partitions.md`](indepth/storage_and_partitions.md) → [`versioning-philosophy.md`](versioning-philosophy.md) |
| **Building a DIY unit** | [`diy-guide.md`](diy-guide.md) → [`hardware.md`](hardware.md) |
| **Auditing quality** | [`indepth/architecture_audit_status.md`](indepth/architecture_audit_status.md) → [`indepth/test_coverage_matrix.md`](indepth/test_coverage_matrix.md) |

---

## 2. Chapter Walkthrough

### Part A: Orientation

| # | Document | What it answers |
| :---: | :--- | :--- |
| A1 | [`firmware.md`](firmware.md) | One-page system overview: layers, ports, core mechanics, partitions, workflows |
| A2 | [`hardware.md`](hardware.md) | Pinout, level shifting, power sensing, identity and the rainbow table |
| A3 | [`development.md`](development.md) | Repo layout, composition model, `build.py` commands |
| A4 | [`indepth/architecture_overview.md`](indepth/architecture_overview.md) | Mediator design, boot and loop order, domain map, eleven invariants |

### Part B: Module Specifications (`docs/indepth/`, one per domain, same template)

| # | Document | Code | Tests |
| :---: | :--- | :--- | :--- |
| B1 | [`hardware_identity_and_provisioning.md`](indepth/hardware_identity_and_provisioning.md) | `modules/hardware/` (identity, factory data, guard, calibration, descriptor, HAL) | `test_factory_structs`, `test_factory_calibration` |
| B2 | [`power_monitoring.md`](indepth/power_monitoring.md) | `modules/power/` | `test_power_monitor` |
| B3 | [`system_lifecycle_and_ota.md`](indepth/system_lifecycle_and_ota.md) | `modules/lifecycle/` | `test_system_lifecycle`, `test_ota_rollback`, `test_ota_multi_boot`, `test_system_evaluator` |
| B4 | [`hvac_bus_monitor_and_recipes.md`](indepth/hvac_bus_monitor_and_recipes.md) | `modules/hvac/bus_monitor`, `hvac_config` | `test_bus_monitor`, `test_hvac_config` |
| B5 | [`uart_sandbox.md`](indepth/uart_sandbox.md) | `modules/hvac/uart_sandbox` | `test_uart_sandbox` |
| B6 | [`telemetry_and_diagnostics.md`](indepth/telemetry_and_diagnostics.md) | `modules/telemetry/` | `test_diag_orchestrator`, `test_flight_log_buffer`, `test_diagnostic_tag_filter`, `test_telemetry_dispatcher` |
| B7 | [`events_and_status_led.md`](indepth/events_and_status_led.md) | `modules/events/`, `status_led_manager` | `test_event_dispatcher`, `test_status_led` |
| B8 | [`captive_portal.md`](indepth/captive_portal.md) | `components/captive_portal/` | none |

### Part C: Cross-Cutting References

| # | Document | What it answers |
| :---: | :--- | :--- |
| C1 | [`indepth/storage_and_partitions.md`](indepth/storage_and_partitions.md) | Flash map, what lives in eFuse, NVS, RTC and RAM, factory block layout, artifacts |
| C2 | [`indepth/ha_interface_reference.md`](indepth/ha_interface_reference.md) | Services, telemetry slice fields, events, entities, YAML options |
| C3 | [`indepth/unit_testing_guide.md`](indepth/unit_testing_guide.md) | How testing works, how to add a test, review checklist |
| C4 | [`indepth/test_coverage_matrix.md`](indepth/test_coverage_matrix.md) | What is covered by which test, and the gaps |
| C5 | [`indepth/architecture_audit_status.md`](indepth/architecture_audit_status.md) | Findings register: fixed, partial, open, with severity |

### Part D: Brands, Release and Factory

| # | Document | What it answers |
| :---: | :--- | :--- |
| D1 | [`adding-brands.md`](adding-brands.md) | Creating a brand YAML |
| D2 | [`compatibility-matrix.md`](compatibility-matrix.md), `compatibility.json` | Supported units and wiring tiers |
| D3 | [`versioning-philosophy.md`](versioning-philosophy.md) | SemVer for firmware vs hardware, scoped brand tags |
| D4 | [`../production/README.md`](../production/README.md) | Factory, jig and release CLI |
| D5 | [`../production/docs/manufacturing.md`](../production/docs/manufacturing.md) | Artifact structure, inspection, flashing |
| D6 | [`../production/docs/versioning_and_pipeline_architecture.md`](../production/docs/versioning_and_pipeline_architecture.md) | Release pipeline, channels, board revision handling |
| D7 | [`../production/docs/home_assistant_ota_triage.md`](../production/docs/home_assistant_ota_triage.md) | How Home Assistant update entities choose a binary |
| D8 | [`../production/docs/rogue_firmware_and_ota_rollback_testing.md`](../production/docs/rogue_firmware_and_ota_rollback_testing.md) | Bench matrix of fault profiles for rollback validation |
| D9 | [`diy-guide.md`](diy-guide.md) | Building a unit on a dev board |

### Part E: Reference Material

| Document | Notes |
| :--- | :--- |
| [`references/upstream_cn105_uart0_collision.md`](references/upstream_cn105_uart0_collision.md) | Upstream issue/PR draft for the CN105 driver; background for the UART sandbox |
| [`mockups/captive_portal_preview.html`](mockups/captive_portal_preview.html) | Visual preview of the portal page |
| [`index.html`](index.html) | Static project landing page |

---

## 3. Find It Fast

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
| What is known to be wrong or unfinished | [`indepth/architecture_audit_status.md`](indepth/architecture_audit_status.md) §2 |
| The rules every contributor and agent must follow | [`../AGENTS.md`](../AGENTS.md) |

---

## 4. Documentation Coverage Audit

How completely each area of the repository is documented, and what to write next.

| Area | Documented in | Status |
| :--- | :--- | :---: |
| C++ core, all nine modules and the vendored captive portal | Part B | **Complete** |
| Flash, NVS, eFuse, RTC, factory block | C1 | **Complete** |
| Home Assistant surface (services, slices, events, entities, YAML keys) | C2 | **Complete** |
| Testing method and current coverage | C3, C4 | **Complete** |
| Known issues and decisions | C5 | **Complete** (kept current by process, see §5) |
| Fault-injection profiles | B3 §5, D8 | Partial: the profiles are listed; there is no per-profile expected-outcome table in the specs |
| Toolchain internals (`toolchain/`: composer, boards, channels, docker runner, memory analyzer, binary inspector, build lock, git tracker) | `development.md`, D4-D6 | **Gap:** no module-level spec; behavior is described only through CLI usage |
| Release tooling (`production/ops/`: release, sync_ha, git_sync, github_client, binary_splicer, sniffer, bench drivers) | D4-D8 | Partial: workflows documented, per-tool contracts are not |
| Console output reference (boot banner layout, health block fields, `[OPENHVAC:...]` markers) | B6 (mechanics only) | **Gap:** no field-by-field reference; the banner is read from code |
| Security model (identity signature, OTA trust and brand lineage, portal credentials, diagnostic port exposure) | scattered findings F-01, F-08, F-21 | **Gap:** needs one `security_model.md`; TCP 8888 is unauthenticated and plain text by design |
| Consolidated resource budget (flash, DRAM, IRAM, stack per task, per-module RAM) | §4 of each spec, audit baseline | **Gap:** no single table to review against before adding features |
| `ha-openhvac` integration (separate repository) | C2 (firmware side only) | Out of repo: link the integration's own docs here |
| RP2040 test jig firmware (separate repository) | mentioned in B5 and D5 | Out of repo |
| Per-brand wiring and quirks | D2, brand YAML comments | Partial: no per-brand page; protocol defaults are in the UART sandbox spec §3.4 |
| Troubleshooting guide (symptom → cause → check) | spread across specs | **Gap:** a short runbook built from the specs would help field support |
| Glossary | §6 below | Started here |

Recommended next documents, in order of value: **security model**, **console output reference**, **resource budget**,
**toolchain spec**, **troubleshooting runbook**.

---

## 5. Keeping the Docs Honest

1. **One spec per domain**, written with [`indepth/MODULE_TEMPLATE.md`](indepth/MODULE_TEMPLATE.md). Behavior claims must name the function, constant or file they come from.
2. **Open problems live in two places on purpose:** the spec's §6 (the detail) and the register in C5 (the status). Close both together.
3. **A change that moves behavior updates its spec in the same commit**, and the coverage row if tests change.
4. **Dated numbers** (sizes, headroom, test counts) carry a date; re-measure instead of editing by hand.
5. **No plans in the spec set.** A plan or audit becomes a register entry or a spec section; once done it is deleted. Superseded
   documents (the old hardening plan, two unit-test audits, the boundary audit and the readiness report) were removed on 2026-11-26 after
   their findings were re-checked and folded into C5.
6. **Verify before publishing:** run `python production/build_production.py --test` and the Docker build of the Mitsubishi target.

---

## 6. Glossary

| Term | Meaning |
| :--- | :--- |
| **Rainbow Table** | The compiled, read-only array of known board revisions (`HARDWARE_VARIANTS`) with their pins, divider and voltage limits |
| **factory_data** | The signed 96-byte identity block at `0x3FF000`; the normal production identity source (eFuse is optional and wins when valid) |
| **Unprovisioned** | Neither eFuse nor `factory_data` valid; the firmware halts |
| **Trial / probation** | The first 30 s (extended to 300 s without Wi-Fi) of a newly installed OTA image, before it is committed |
| **Committed / sealed** | The image passed qualification and was marked valid; rollback no longer applies |
| **Safe Recovery** | Mode entered after 3 unstable reboots on a committed image: bus and diag server skipped, Wi-Fi forced on |
| **Unstable reboot** | A restart that is not a brownout and not preceded by 30 s of stable runtime |
| **Recipe** | The 32-byte NVS record describing a unit's UART parameters and polarity |
| **Sandbox** | The linker-level wrappers that redirect or block third-party UART and GPIO calls |
| **Semaphore (replay)** | The gate that keeps live output off the diagnostic stream while the boot log replays |
| **Slice** | One bounded JSON telemetry response (`static`, `live`, `ota`, `power`, `bus`, `system`) |
| **Latched event** | A boot-time event held until Home Assistant is connected, then sent once |
| **Debounced event** | A recurring event sent immediately on change, then rate-limited with a settled trailing update |
| **SIL** | Software-in-the-loop: the host-native C++ test build |
