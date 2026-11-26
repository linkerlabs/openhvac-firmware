# Module Specification: Hardware Identity & Provisioning

> `BoardProfile` rainbow table, `BoardResolver`, `HardwareIdentity`, `FactoryData`, `ProvisioningGuard`,
> `FactoryCalibration`, the binary descriptor and the hardware abstraction layer.
> Follows [`MODULE_TEMPLATE.md`](MODULE_TEMPLATE.md). Flash layout and NVS: [`storage_and_partitions.md`](storage_and_partitions.md).
> Power measurement that consumes the profile: [`power_monitoring.md`](power_monitoring.md).

---

## 1. Domain Identity & Bounded Context

| Attribute | Specification |
| :--- | :--- |
| **Modules** | `BoardResolver`, `HardwareIdentity`, `FactoryData`, `ProvisioningGuard`, `FactoryCalibration`, `OpenHvacBinaryDescriptor`, `openhvac_hal.h` |
| **Source Directory** | `components/openhvac_core/modules/hardware/` |
| **Domain Scope** | Silicon identity, hardware safety gate, factory provisioning |
| **Mediator Accessor** | `core.identity()` (`HardwareIdentity`) |
| **Primary Consumers** | `OpenHVACCore` (boot sequencing, `is_hardware_safe()`), `PowerMonitor` (profile), `SystemEvaluator`, `BootBanner`, `TelemetryDispatcher` (`static` slice) |
| **Tests** | `test_factory_structs.cpp` (identity CRC, factory block), `test_factory_calibration.cpp`, `test_ota_rollback.cpp` (descriptor), `test_telemetry_dispatcher.cpp` (profile use) |

### 1.1 Architectural Purpose

One firmware image runs on several hardware revisions. This domain answers, before anything touches a pin: *what
board is this, who made it, and is this firmware allowed to drive it?* It also supplies the electrical constants
(ADC pin, divider, voltage limits) that the rest of the firmware reads from the resolved `BoardProfile` instead of
hard-coding.

### 1.2 Boundary Guardrails

- **Strictly owns**
  - The immutable rainbow table `HARDWARE_VARIANTS[]` (`board_variants.h`).
  - The 12-byte eFuse identity layout and the 96-byte factory block layout.
  - The authority order (eFuse, then factory partition, then unprovisioned).
  - The halt-on-unprovisioned behavior and the boot-pin factory window.
- **Strictly delegated / out of bounds**
  - Reading voltages or judging rail health: `PowerMonitor`.
  - Burning eFuse or building the factory partition: host tooling (`production/ops/factory_data_generator.py`).
  - Flash layout: `yaml/board/partitions.csv`.
  - Reset-reason and reboot-counter logic: `SystemLifecycle` (it only *calls* `ProvisioningGuard`).

---

## 2. Architecture & State Model

### 2.1 Component Architecture

```mermaid
classDiagram
    class BoardProfile {
        <<struct, const table>>
        rev_major, rev_minor
        hw_sku, rev_name
        adc_pin, divider_ratio
        power_target, nominal_cal_mv
        min_operating_v, max_operating_v
        status_led_pin, led_inverted
        shifter_en_pin, ext_sensor_pin
    }
    class SiliconIdentity {
        <<packed, 12 B>>
        magic, pcb_major, pcb_minor
        hw_variant, mfg_year, mfg_week
        schema_ver, crc16
    }
    class BoardResolver {
        <<static, cached>>
        +get() BoardProfile
        +get_identity() SiliconIdentity
        +is_unprovisioned() bool
        +is_bench_mode() bool
        +is_future_revision() bool
    }
    class FactoryData {
        <<static>>
        +read(block) bool
        +read_identity(id) bool
        +read_calibration(...) bool
    }
    class HardwareIdentity {
        +resolve()
        +is_profile_mismatch() bool
        +get_profile() BoardProfile*
    }
    class ProvisioningGuard {
        <<static>>
        +halt_if_unprovisioned(led)
        +evaluate_boot_window(led, mode) RadioMode
    }
    BoardResolver --> BoardProfile : selects from table
    BoardResolver --> SiliconIdentity : fills
    BoardResolver --> FactoryData : fallback source
    HardwareIdentity --> BoardResolver : resolve()
    ProvisioningGuard --> BoardResolver : unprovisioned?
```

### 2.2 Identity Resolution (runs once, cached)

```mermaid
flowchart TD
    S[BoardResolver::get] --> E{eFuse BLK3 valid?<br/>magic, schema 1, CRC16 ok}
    E -- yes --> EF[source: eFuse OTP, locked]
    E -- no --> F{factory_data partition valid?}
    F -- yes --> BN[source: BENCH PROTOTYPE<br/>is_bench_mode = true]
    F -- no --> U[source: UNPROVISIONED<br/>is_unprovisioned = true]
    EF --> L[find_variant by pcb_major.pcb_minor]
    BN --> L
    U --> L1[look up Rev 1.0 only to keep pointers valid]
    L --> K{revision in table?}
    K -- yes --> P[active profile]
    K -- no --> FU[is_future_revision = true<br/>profile = last table entry]
    L1 --> P
    FU --> P
```

| Outcome | `IdentitySource` | Effect |
| :--- | :--- | :--- |
| eFuse valid | `EFUSE_OTP` | Normal production board |
| eFuse blank, factory block valid | `BENCH_PROTOTYPE` | Allowed to run; banner shows the bench source |
| Neither valid | `UNPROVISIONED` | `ProvisioningGuard::halt_if_unprovisioned()` stops boot (see §3.2) |
| Revision not in table | unchanged | `HardwareIdentity::profile_mismatch = true`; `is_hardware_safe()` becomes false; LED hardware-fault pattern; `profile_mismatch` event |

### 2.3 Rainbow Table

| Field | Rev 1.0 (`OH-ESP32-R10`) | Rev 1.1 (`OH-ESP32-R11`) |
| :--- | :--- | :--- |
| Power sense target | Internal 3.3 V buck rail | HVAC bus input line |
| ADC pin | `GPIO33` | `GPIO36` |
| Divider ratio | 2.0 (100 k / 100 k) | 15.70588 ((100 k + 6.8 k) / 6.8 k) |
| Nominal calibration | 3300 mV | 12000 mV |
| Operating window | 3.0 V to 3.6 V | 4.2 V to 24.0 V |
| Status LED | `GPIO2`, active high | `GPIO2`, active high |
| Shifter enable / ext. sensor pin | not present (`-1`) | not present (`-1`) |

Only `yaml/board/rev1_0.yaml` exists as a build profile today; Rev 1.1 is table-ready so the same binary can
recognize it. `HardwareIdentity` exposes the revision as the string `"MAJOR.MINOR"`; PCBs have no patch number.

---

## 3. Component Interaction & Mechanics

### 3.1 Data Layouts

**eFuse identity (`SiliconIdentity`, 12 bytes, `EFUSE_BLK3`)**

| Bytes | Field | Notes |
| :--- | :--- | :--- |
| 0-3 | `magic` | `OPENHVAC_EFUSE_MAGIC = 0x48564143` |
| 4 | `pcb_major` | |
| 5 | `pcb_minor` | |
| 6 | `hw_variant` | 0 = standard BOM |
| 7 | `mfg_year` | two digits, 26 = 2026 |
| 8 | `mfg_week` | 1-53 |
| 9 | `schema_ver` | must be 1 |
| 10-11 | `crc16` | CRC-16-CCITT (poly `0x1021`, init `0xFFFF`) over bytes 0-9 |

**Factory block (`OpenHVACFactoryV1Block`, 96 bytes at `factory_data`, flash `0x3FF000`)**

| Bytes | Field | Notes |
| :--- | :--- | :--- |
| 0-7 | header | `magic 0x43415648`, `struct_version 1`, `payload_len 32` (accepted range 32-4032) |
| 8-31 | body | `pcb_major, pcb_minor, hw_variant, mfg_year, mfg_week, key_id, sku[2], hw_flags (u32), reserved[12]` |
| 32-95 | `signature[64]` | see the warning below |

Validity (`is_factory_block_valid`): magic and version match, `payload_len` in range, `mfg_week` 1-53, `mfg_year >= 24`.
`hw_flags` describes populated circuits (inverting shifter, RS-485, GPIO36 VIN sense, external antenna, opto isolation).

> **Signature is not verified on the device.** The tooling's default signature is the SHA-512 digest of the payload,
> not an Ed25519 signature, unless a real 64-byte signature is supplied. `HardwareIdentity::is_hardware_signed()`
> only checks that the field is non-empty, and the banner prints it as "Ed25519 Provisioned". Treat it as a
> provenance marker, not authentication (see §6).

### 3.2 Boot Gates

`ProvisioningGuard` has two entry points, both called from the boot path:

| Gate | Condition | Action |
| :--- | :--- | :--- |
| `halt_if_unprovisioned` | `BoardResolver::is_unprovisioned()` | Print the flashing instructions (`--factory-data rev1_0`, write to `0x3ff000`) and loop forever: 25 LED blinks, then a console reminder. The device never reaches Wi-Fi or the HVAC bus |
| `evaluate_boot_window` | Called from `SystemLifecycle::setup()` after `init()` | If `SystemLifecycle::is_rtc_recovery_override()` (3 or more unstable reboots), return `RECOVERY_OVERRIDE`: Wi-Fi forced on, factory window skipped. Otherwise sample `GPIO0` for up to 500 ms; held low continuously for 300 ms returns `NO_RADIO_CAL` and disables Wi-Fi |

`RadioMode` values: `NORMAL_WIFI`, `NO_RADIO_CAL` (factory calibration window, zero RF), `RECOVERY_OVERRIDE`.

### 3.3 Self-Calibration

In `NO_RADIO_CAL` mode, `FactoryCalibration::execute_self_calibration` oversamples the ADC 128 times, computes
`divider = (target_mV * 1000) / pin_mV` in milli-units, rejects a pin voltage below 200 mV (unpowered) or a divider
outside 0.5 to 25.0, and blinks the LED three times on success. The math (`compute_divider_ratio_milli`,
`is_divider_in_bounds`, `is_divider_within_tolerance`, `resolve_target_voltage_mv`) is pure and host-tested.

> **The result is currently logged but not stored or applied.** It reports "Calibrated in-memory", the caller in
> `bootstrap_hardware()` discards it, and `PowerMonitor` always uses `BoardProfile::divider_ratio`. The header
> comment that says the result is written to a `factory_cal` NVS partition is stale. See §6.

### 3.4 Binary Descriptor

`OpenHvacBinaryDescriptor` (80 bytes, magic `0x4F485643`, struct version 1) is embedded in `.rodata` at a fixed
offset (`0x120` in the app image) and anchored with `anchor_openhvac_descriptor()` so `--gc-sections` cannot drop it.
It carries brand, firmware version, git commit, build date and time, and an `OFFICIAL` flag. `PartitionInspector`
and `production/build_production.py --inspect` find it with `find_descriptor_in_buffer` (4-byte aligned scan, with
null-termination checks) to decide whether an image is compatible and official.

### 3.5 Hardware Abstraction Layer

`openhvac_hal.h` provides `openhvac_gpio_*`, `openhvac_delay_ms` and `openhvac_adc_sample_mv` with three
implementations selected at compile time: ESP-IDF drivers, the Arduino core and a host stub (ADC returns 3300 mV).
This is what lets calibration, power and the LED run in the host test suite without mocking the OS.
`OPENHVAC_RTC_ATTR` (`RTC_NOINIT_ATTR` on ESP32) is defined here for RTC-resident state.

### 3.6 Boot Sequence Position

```mermaid
sequenceDiagram
    autonumber
    participant Core as OpenHVACCore
    participant LC as SystemLifecycle
    participant ID as HardwareIdentity
    participant PG as ProvisioningGuard
    participant PWR as PowerMonitor

    Core->>LC: setup(led_pin, NORMAL_WIFI)
    LC->>PG: evaluate_boot_window(...)
    Core->>ID: resolve()
    ID->>ID: BoardResolver::get() (eFuse, factory data, table)
    Core->>PG: halt_if_unprovisioned(led_pin)
    Core->>PWR: setup(profile)
```

---

## 4. Hardware & Memory Constraints

| Constraint | Budget / Value | Rationale |
| :--- | :--- | :--- |
| **Execution context** | Boot only, before the cooperative loop | `resolve()` is called once; `BoardResolver::get()` caches |
| **Blocking** | Yes, by design | The boot-pin window (500 ms) and the unprovisioned halt block, because nothing else may run yet |
| **Flash reads** | 96 bytes from `factory_data`, read-only | The partition is marked `readonly` in `partitions.csv` |
| **eFuse** | Read only (`BLK3`) | Burning is a host-side factory step |
| **Heap** | `HardwareIdentity` holds `std::string` members | Set once at boot; audit item in [`architecture_audit_status.md`](architecture_audit_status.md) |
| **RTC memory** | Not used here | Reboot counters belong to `SystemLifecycle` |
| **Console output** | `fputs` + `fflush` | Halt and bench messages comply with the nano-printf rule |

---

## 5. Public API Specification & Usage

```cpp
// Boot (OpenHVACCore::bootstrap_hardware)
identity_.resolve();
const BoardProfile *hw = identity_.get_profile();
ProvisioningGuard::halt_if_unprovisioned(OPENHVAC_PIN_STATUS_LED);

// Queries
bool  HardwareIdentity::is_profile_mismatch() const;   // revision newer than the table
HalSyncState HardwareIdentity::get_hal_sync_state() const;
const char *HardwareIdentity::get_hw_sku(const BoardProfile *hw = nullptr) const;
bool  HardwareIdentity::is_hardware_signed() const;    // signature present, not verified

// Pure helpers (host-tested)
uint16_t calculate_identity_crc16(const SiliconIdentity &id);
bool is_factory_block_valid(const OpenHVACFactoryV1Block &block);
```

```yaml
# Identity is exposed to Home Assistant through the `static` telemetry slice
# (brand, board_name, board_rev, hw_sku, identity_status, mfg_batch, boot_count, ...):
#   service: esphome.<node>_request_telemetry   data: { subpath: "static" }
```

Build-time inputs: `yaml/board/<board>.yaml` substitutions `board_name`, `board_rev` (`"MAJOR.MINOR"`),
`schema_version`; the toolchain (`toolchain/boards.py`) validates them fail-fast and generates `build_info.h`
(`OPENHVAC_BOARD_NAME`, `OPENHVAC_BOARD_REV`, pin defines). `linter_defaults.h` supplies dummy values for IDEs only.

---

## 6. Known Decoupling Opportunities & Future Improvements

- **Signature is a placeholder.** Either verify an Ed25519 signature on the device (public key in firmware, `key_id`
  selecting it) or rename the field and banner text so it does not imply authentication.
- **Self-calibration result is dropped.** Decide: persist the divider to the user NVS and let `PowerMonitor` prefer it,
  or remove the calibration mode. Fix the stale `factory_cal` comment either way.
- **`HalSyncState::HEALED_NVS_FROM_EFUSE` is unreachable.** `BoardResolver::is_auto_healed()` is never set to true. Remove the
  state or implement the healing it was meant to report.
- **`BoardResolver` exposes mutable statics.** `is_unprovisioned()`, `is_bench_mode()`, `get_identity()` return
  non-const references to function-local statics, and `force_variant()` casts away `const`. A narrow const accessor
  plus a test-only injection seam would remove that.
- **A future revision silently borrows the last table entry's pins.** It is flagged as a mismatch and the device runs in
  the hardware-fault state, but the active profile is still Rev 1.1's. If that is not desired, fall back to a
  safe "no ADC, no shifter" profile.
- **Compiled revision is not cross-checked.** `board_rev` from YAML becomes `CompiledProfileFallback` and is used only
  in the mismatch event payload; a Rev 1.1 board running a Rev 1.0 build is not reported as a mismatch.
- **`HardwareIdentity` allocates.** `board_name`, `board_rev`, `mfg_batch`, `auth_sig` are `std::string`; fixed `char`
  buffers would match the project's zero-allocation direction.
