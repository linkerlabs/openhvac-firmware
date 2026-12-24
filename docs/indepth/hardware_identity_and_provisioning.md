# Module Specification: Hardware Identity & Provisioning

> `BoardProfile` variant table, `resolve_board_descriptor`, `HardwareIdentity`, `FactoryData`, `ProvisioningGuard`,
> `FactoryCalibration`, the binary descriptor and the hardware abstraction layer.
> Flash layout and NVS: [`storage_and_partitions.md`](storage_and_partitions.md).
> Power measurement that consumes the profile: [`power_monitoring.md`](power_monitoring.md).

---

## 1. Domain Identity & Bounded Context

| Attribute | Specification |
| :--- | :--- |
| **Modules** | `board_descriptor` (pure resolver), `HardwareIdentity`, `FactoryData`, `ProvisioningGuard`, `FactoryCalibration`, `OpenHvacBinaryDescriptor`, `openhvac_hal.h` |
| **Source Directory** | `components/openhvac_core/modules/hardware/` |
| **Domain Scope** | Board identity, hardware profile selection, who may use the HVAC bus, factory provisioning gates |
| **Mediator Accessor** | `core.identity()` (`HardwareIdentity`) |
| **Primary Consumers** | `OpenHVACCore` (boot sequencing), `PowerMonitor` (profile), `SystemEvaluator`, `BootBanner`, `TelemetryDispatcher` (`static` slice) |
| **Tests** | `test_board_descriptor.cpp` (resolver, identity, precedence), `test_factory_structs.cpp`, `test_factory_calibration.cpp`, `test_bus_gate.cpp`, `test_telemetry_dispatcher.cpp`; Python `tests/test_board_variant_consistency.py` |

### 1.1 Architectural Purpose

**Every firmware runs on every PCB revision.** Hardware behavior is chosen at boot from the board's descriptor, never
at compile time. This domain answers, before anything touches a pin: *which revision is this board, and which
hardware profile does it get?* The C++ board table `HARDWARE_VARIANTS` (`board_variants.h`) is the single source of
truth for per-board hardware: LED, bus, direction, pull-up and sense pins, divider ratios, calibration voltage and
operating limits. One block per board, found by model, revision and the RS485 flag.

Frozen across all revisions and therefore allowed to stay compile-time (`build_info.h` macros): HVAC UART TX/RX
(`GPIO17`/`GPIO16`), console (`GPIO1`/`GPIO3`). The status LED pin is not: it comes from the board table at boot.

### 1.2 Boundary Guardrails

- **Strictly owns**
  - The variant table `HARDWARE_VARIANTS[]`, the pure resolver `resolve_board_descriptor()` and the bus decision
    `evaluate_hvac_bus()`.
  - The eFuse identity layout (12 B) and the factory block layout (96 B).
  - The authority order and the halt-on-unprovisioned behavior.
  - The boot-pin factory window (`ProvisioningGuard::evaluate_boot_window`).
- **Strictly delegated / out of bounds**
  - Judging rail health: `PowerMonitor`.
  - Writing eFuse or `factory_data`: host tooling and the factory. The device only reads.
  - Verifying the Ed25519 signature: factory tooling. The device never does.
  - Reset-reason and reboot counters: `SystemLifecycle`. It receives the `RadioMode` from `OpenHVACCore`.
  - Flash layout: `yaml/board/partitions.csv`.

---

## 2. Architecture & State Model

### 2.1 Component Architecture

```mermaid
classDiagram
    class BoardProfile {
        <<const table row>>
        model, rev, rs485, hw_sku
        bus_supported
        led_pin, bus, rs485_dir_pin
        rx_pullup_pin, rx_sense_pin
        vin_sense, rail_sense
    }
    class IdentityInputs {
        efuse_valid, efuse (12 B)
        factory_valid, factory (96 B)
    }
    class BoardDescriptor {
        source: EFUSE_OTP / FACTORY_DATA / UNPROVISIONED
        rev_major, rev_minor, model
        mfg_year, mfg_week, hw_flags
        has_signature, unknown_revision
        unknown_model, unknown_hw_flags
        revision_conflict, hw_flags_conflict, model_conflict
        profile*
    }
    class HardwareIdentity {
        -BoardDescriptor desc_
        +resolve()
        +resolve(IdentityInputs)
        +get_profile() BoardProfile*
        +get_pin_profile() BoardProfile*
        +get_led_pin() int
        +get_bus_verdict() BusVerdict
        +ensure_resolved()
        +is_provisioned() bool
        +is_unknown_revision() bool
        +has_revision_conflict() bool
        +is_hardware_signed() bool
        +get_board_rev() const char*
    }
    class ProvisioningGuard {
        <<static>>
        +halt_if_unprovisioned(provisioned)
        +evaluate_boot_window(led, mode) RadioMode
    }
    IdentityInputs --> BoardDescriptor : resolve_board_descriptor() (pure)
    BoardDescriptor --> BoardProfile : points into HARDWARE_VARIANTS
    HardwareIdentity *-- BoardDescriptor : sole owner
```

### 2.2 Identity Resolution (runs once, on the first `ensure_resolved()`)

The first caller is the status LED pin (`BoardLedPin`, set up by ESPHome before `App.setup()`), then the UART pin gate
([sandbox](uart_sandbox.md#23-bus-gate)) and the core, which all use `device_identity()`. `read_identity_inputs()` is the only ESP32-specific step: it reads eFuse `BLK3` and the `factory_data` partition.
`resolve_board_descriptor()` is pure and does all validation (eFuse magic, layout 3 and CRC16; factory magic, version 2,
payload length 32, CRC-32, week and year ranges).

```mermaid
stateDiagram-v2
    [*] --> CheckEfuse
    CheckEfuse --> EfuseWins : eFuse valid
    CheckEfuse --> CheckFactory : eFuse blank or corrupt
    CheckFactory --> FactoryWins : factory_data valid (normal production)
    CheckFactory --> Unprovisioned : neither valid
    EfuseWins --> Conflict : factory_data valid and model, revision or flags 0-7 differ
    EfuseWins --> Lookup
    Conflict --> Lookup : conflict recorded (RAM only)
    FactoryWins --> Lookup
    Lookup --> Known : model, revision, RS485 in HARDWARE_VARIANTS
    Lookup --> Unknown : not in table
    Unknown --> BusOff : no profile, no LED pin
    Known --> BusOn : evaluate_hvac_bus() allows it
    Known --> BusOff : any other reason
    BusOn --> [*]
    BusOff --> [*] : online, no HVAC library, no pin map
    Unprovisioned --> [*] : ProvisioningGuard halts
```

| Inputs | `source` (`identity_source`) | Result |
| :--- | :--- | :--- |
| eFuse valid | `EFUSE_OTP` (1) | eFuse wins for model, revision, hardware flags 0-7 and manufacturing date; flags 8-31 come from a valid `factory_data` block |
| eFuse valid and `factory_data` valid, models differ | `EFUSE_OTP` (1) | `model_conflict = true` (banner notice, bus off) |
| eFuse valid and `factory_data` valid, revisions differ | `EFUSE_OTP` (1) | `revision_conflict = true` (banner notice and `rev_conflict` telemetry key; nothing is rewritten; bus off) |
| eFuse valid and `factory_data` valid, hardware flags 0-7 differ | `EFUSE_OTP` (1) | `hw_flags_conflict = true` (banner notice and telemetry key; the eFuse flags are reported; bus off) |
| Only `factory_data` valid | `FACTORY_DATA` (2) | Normal production case |
| Neither valid | `UNPROVISIONED` (3) | `ProvisioningGuard::halt_if_unprovisioned` stops boot |
| Revision not in the table | unchanged | No profile, no LED pin, bus off, `unknown_revision = true`, `profile_mismatch` event once. Not a hardware fault: no LED fault, no `DEGRADED_OPERATION`, no `flash_status "degraded"` |

`hw_flags` (from a valid eFuse identity, else from `factory_data`) marks only optional populated parts (inverting shifter, RS-485, external antenna,
opto isolation). Bit 2 is reserved; the revision defines the ADC pin.

The model is two letters (`OH`; `OT` is reserved). A model the firmware does not know, or a flag in bits 0-7 that it does not
define, is shown as a banner notice and keeps the bus off. An update for another model than the board's is refused
([lifecycle and OTA](system_lifecycle_and_ota.md)).

**Who may use the bus** (`evaluate_hvac_bus()`, first reason that applies):

| Reason (`BusVerdict`) | Text |
| :--- | :--- |
| `NOT_PROVISIONED` | no valid board label |
| `MODEL_CONFLICT`, `REVISION_CONFLICT`, `FLAGS_CONFLICT` | eFuse and label differ in model, revision, hardware flags |
| `UNKNOWN_MODEL` | unknown product model |
| `UNKNOWN_REVISION` | unknown PCB revision |
| `REVISION_NOT_SUPPORTED` | PCB revision not supported yet |
| `UNKNOWN_HW_FLAG` | unknown hardware flag |
| `RS485_NOT_SUPPORTED` | RS485 flag on a revision without an RS485 board in the table (Rev 1.0) |
| `INVERTING_SHIFTER_NOT_SUPPORTED`, `OPTO_ISOLATED_NOT_SUPPORTED` | no supported board has it |
| `ALLOWED` | allowed |

`external_antenna` and flag bits 8-31 never matter. On a refused board `get_pin_profile()` is `nullptr`: the power monitor
takes no reading and raises no fault, self-calibration is refused, `adc_divider` reads 0 and the supply voltage sensor is
unknown. `get_board_rev()` still reports the real revision.

**Status LED pin** (`board_led_pin()`): the `led_pin` of the listed board, also with the bus off. A board that is not listed
(unknown model or revision, RS485 flag on Rev 1.0) and a unit without a valid label drive no LED pin.

### 2.3 Variant Table

The Rev 1.1 boards are not built and their bus is not supported ([hardware](../reference/hardware.md#other-revisions-designed-not-built)).
All pins: [identity layouts, boards](../reference/identity_layout.md#boards).

| Field | OH 1.0 UART | OH 1.1 UART | OH 1.1 RS485 |
| :--- | :--- | :--- | :--- |
| Part number | `OH-ESP32-R10` | `OH-ESP32-R11` | `OH-ESP32-R11` |
| HVAC bus | supported | not supported (not tested) | not supported (not tested) |
| Status LED | `GPIO2` | `GPIO13` | `GPIO13` |
| Input sense | none | `GPIO32`, 15.706, 4.2 V to 24.0 V, calibration 12000 mV | the same |
| 3.3 V rail sense | `GPIO33`, 2.0, 3.0 V to 3.6 V, calibration 3300 mV | `GPIO34`, the same values | `GPIO34`, the same values |

The power monitor and self-calibration use the input sense where the board has one, else the rail sense (`monitored_sense()`).

`yaml/board/esp32_4mb.yaml` says how the image is built and names the frozen pins; its `board_rev` must exist in the
table (`tests/test_board_variant_consistency.py`). Factory data does not come from it: the named variants are in
`data/hardware_variants.json`, used by `build.py --factory-data` (DIY, unsigned) and attached to each release for the factory,
which writes and signs the block for every unit.

---

## 3. Component Interaction & Mechanics

### 3.1 Data Layouts

The byte maps, versions, checks and worked examples of the three layouts are in
[identity layouts](../reference/identity_layout.md), generated from the headers:

- the eFuse identity (`SiliconIdentity`, `EFUSE_BLK3`);
- the factory block (`OpenHVACFactoryBlock`, at the start of `factory_data`);
- the setup hotspot password block (`OpenHVACApPasswordBlock`, behind it in the same partition, optional, outside the signature).

The factory derives the password and writes the block; the firmware only reads it, during `openhvac_core` setup and before Wi-Fi,
and sets it on the setup hotspot (WPA2). Without a block, or with one that fails any check, the hotspot stays open, so a unit can
always be recovered. The password is never part of `id_block`, telemetry, events or the diagnostics stream. ESPHome itself prints
it under the `wifi` log tag when the hotspot starts (console, and API log subscribers); no brand's diagnostic tag list may select
`wifi` (`tests/test_build_guards.py`).

**Machine-readable layout (`contract/factory_data.json`).** `toolchain/factory_contract.py` generates it, and the
[identity layouts](../reference/identity_layout.md) page, from the sources:

| Key | Source | Content |
| :--- | :--- | :--- |
| top level, `hw_flags`, `ap_password` | `factory_data.h` | partition name, magic, struct version, the block as a Python `struct` format string with the member names, CRC-32, week and year limits, model codes, worked examples, the flag bits, the hotspot password block |
| `efuse_identity` | `SiliconIdentity` in `board_profile.h` | layout, schema, CRC parameters, example identities as hex |
| `boot_line` | `boot_banner.cpp` | the `printf` format of `[OPENHVAC:BOOT]`, its field names, example lines |
| `setup_hotspot` | `composer.py`, `common.yaml`, `setup_hotspot.cpp` | the network name for the label (`OpenHVAC <MAC6> Setup`), examples, and the log strings the jig looks for in an image |
| `pcb_revisions` | `board_variants.h` | the PCB revisions the firmware has a board profile for, in table order |
| `signature` | `device_authenticity_v2.md` section 2 | how the 64 signature bytes are made, with a known-answer example signed with a public test key |

The host C++ tests check that the firmware accepts the example identities, prints the example lines and
composes the example names. After changing a source run
`python toolchain/factory_contract.py --write` and commit the sources with both generated files;
`tests/test_factory_contract.py` (`python build.py --test`, CI) fails while they differ. Image builds neither read nor
write them. Factory tooling tests read it too and are run by hand. Partition offset and size are
not repeated in it: they come from `yaml/board/partitions.csv`.

> **The device does not verify the signature, and never will.** The factory signs, Home Assistant verifies. It signs
> the 53-byte message `b"OHVC-DEV-ID-MAC" || block[0:32] || MAC` (Ed25519, `key_id` selects the public key; MAC = eFuse base MAC),
> see `device_authenticity_v2.md`. The device only reports whether signature bytes are present: `identity_status "signed"` when
> any of the 64 bytes is non-zero, `"unsigned"` otherwise (the tools write 64 zero bytes when unsigned, never a digest). Unknown
> revision takes precedence: `unknown_revision` > `signed` / `unsigned`. Never read "signed" as "genuine": the device streams the
> whole block (`id_block`, `key_id`, `mac`, `id_source`) in `device_boot` and the `identity` telemetry subpath so Home Assistant can check it.

### 3.2 Boot Sequence

```mermaid
sequenceDiagram
    autonumber
    participant Core as OpenHVACCore
    participant LC as SystemLifecycle
    participant PG as ProvisioningGuard
    participant ID as HardwareIdentity
    participant PWR as PowerMonitor

    Core->>LC: setup() (boot clock, RTC, reset reason)
    Core->>PG: evaluate_boot_window(led, NORMAL_WIFI)
    PG-->>Core: RadioMode
    Core->>LC: set_radio_mode(mode)
    Note over ID: usually resolved already by the UART pin gate (ESPHome UART setup, priority BUS)
    Core->>ID: ensure_resolved() (eFuse + factory_data -> descriptor)
    Core->>PG: halt_if_unprovisioned(is_provisioned)
    Core->>PWR: setup(identity.get_pin_profile())
    Core->>Core: bus refused -> HVAC library marked failed, one ESP_LOGE with the reason
    Core->>Core: unknown revision -> dispatch profile_mismatch (expected = newest known, detected = board rev)
```

| Gate | Condition | Action |
| :--- | :--- | :--- |
| `halt_if_unprovisioned` | `!is_provisioned` | Print flashing instructions (`build.py --factory-data`, write to `0x3ff000`), drive no LED pin, loop forever. Never reaches Wi-Fi or the HVAC bus |
| `evaluate_boot_window` | after `SystemLifecycle::setup()` | 3 or more unstable reboots: `RECOVERY_OVERRIDE` (Wi-Fi forced on). Otherwise `GPIO0` held low 300 ms within 500 ms: `NO_RADIO_CAL` and Wi-Fi disabled |

### 3.3 Self-Calibration

In `NO_RADIO_CAL` mode, `FactoryCalibration::execute_self_calibration` oversamples the ADC 128 times against the
profile's nominal voltage, computes `divider = (target_mV * 1000) / pin_mV`, rejects a pin voltage below 200 mV or a
divider outside 0.5 to 25.0, and blinks the board's LED on success. The math is pure and host-tested. The result is logged but
neither stored nor applied; `PowerMonitor` always uses the ratio of `BoardProfile::monitored_sense()`.

### 3.4 Binary Descriptor and HAL

`OpenHvacBinaryDescriptor` (80 bytes, magic `0x4F485643`) sits in `.rodata` at a fixed offset and carries brand,
version, git commit, build date and the `OFFICIAL` flag; `PartitionInspector` and `--inspect` read it.
`openhvac_hal.h` wraps GPIO, delay and ADC for ESP-IDF, Arduino and a host stub so calibration, power and the LED run
in the host test suite.

---

## 4. Hardware & Memory Constraints

| Constraint | Budget / Value | Rationale |
| :--- | :--- | :--- |
| **Execution context** | Boot only, before the cooperative loop | `ensure_resolved()` reads once |
| **Blocking** | Yes, by design | Boot-pin window (500 ms) and the unprovisioned halt |
| **Flash reads** | 96 bytes (identity) and 36 bytes (hotspot password) from `factory_data`, read-only | Partition is `readonly` in `partitions.csv` |
| **eFuse** | Read only (`BLK3`) | Burning is a host-side factory step |
| **Heap** | None: `HardwareIdentity` holds fixed `char` buffers | Descriptor about 100 bytes; no `std::string` members |
| **Stack** | Banner notices format into buffers of at most 256 bytes | Nano-format `vsnprintf` limit |
| **RTC memory** | Not used here | Counters belong to `SystemLifecycle` |
| **Console output** | `fputs` + `fflush`, or `snprintf` into a sized buffer then `fputs` | Nano-printf rule |

---

## 5. Public API Specification & Usage

```cpp
// Pure, host-tested (board_descriptor.h)
BoardDescriptor resolve_board_descriptor(const IdentityInputs &in);
bool is_efuse_identity_valid(const SiliconIdentity &id);
const BoardProfile *find_board_profile(const char *model, uint8_t major, uint8_t minor, bool rs485);  // nullptr if not listed
BusVerdict evaluate_hvac_bus(const BoardDescriptor &d);
int board_led_pin(const BoardDescriptor &d);                           // NO_PIN if not listed
const BoardProfile *hvac_pin_profile(const BoardDescriptor &d);        // nullptr unless the bus is allowed

// The one identity of the device
HardwareIdentity &device_identity();
BusVerdict device_bus_verdict();

// HardwareIdentity (single owner of one BoardDescriptor)
void resolve();                                   // reads hardware, then resolve(inputs)
void resolve(const IdentityInputs &in);           // host seam
void ensure_resolved();                           // resolves on the first call only
bool is_provisioned() const;
const BoardProfile *get_profile() const;          // for reporting; nullptr for a board that is not listed
int get_led_pin() const;                          // NO_PIN for a board that is not listed
const BoardProfile *get_pin_profile() const;      // for pins; nullptr unless the bus is allowed
BusVerdict get_bus_verdict() const;
IdentitySource get_identity_source_enum() const;  // EFUSE_OTP=1, FACTORY_DATA=2, UNPROVISIONED=3
bool is_unknown_revision() const;
bool has_revision_conflict() const;
bool is_hardware_signed() const;                  // signature bytes present, not verified
const char *get_board_name() const;               // identity::CANONICAL_PROJECT_NAME
const char *get_board_rev() const;                // "MAJOR.MINOR"
const char *get_newest_known_rev() const;
const char *get_mfg_batch() const;                // "20YY-Www"
```

```yaml
# Identity reaches Home Assistant through the `static` telemetry slice (display) and the `identity` slice (authenticity):
#   static:   board_name, board_rev, hw_sku, identity_status, auth_sig (8-byte prefix), identity_source,
#             rev_conflict (only when true), mfg_batch
#   identity: board_name, board_rev, hw_sku_name, identity_status, identity_source_name, mac, id_source, key_id,
#             [id_block] (the 96-byte block as 192 hex chars, for Home Assistant to verify)
# service: esphome.<node>_request_telemetry   data: { subpath: "static" | "identity" }
# `device_boot` carries the same identity keys on every API connect.
```

`openhvac_core:` takes no board name or revision; nothing about the board is compiled in.

---

## 6. Known Decoupling Opportunities & Future Improvements

- **Signature is reported, not verified on the device.** Owner decision: the device does no crypto (no Ed25519 in this
  repository); Home Assistant verifies the streamed block.
- **Self-calibration result is dropped.** Persist the divider and let `PowerMonitor` prefer it, or remove the mode.
- **The `profile_mismatch` event name and the `profile_mismatch` key in the `system` slice** now mean "unknown (future)
  revision". They keep their names for Home Assistant compatibility.
- **`static` carries an 8-byte signature prefix** (display only) because the full 128 hex characters do not fit its 640-byte
  budget; the full block is in the `identity` subpath.
