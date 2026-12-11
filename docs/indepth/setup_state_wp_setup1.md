# WP-SETUP-1: Setup state (onboarding flag) and factory reset

Status: **specified 2026-12-01; firmware implemented 2026-12-01 (uncommitted): host tests green (143 Python, 406 C++), board acceptance (section 11) pending; the details that differ from the text below are in section 13.** Firmware work-package for a coding agent. Follows
`MODULE_TEMPLATE.md` (sections 1 to 6; sections 7 to 11 are the package-specific parts), in the same shape as
[`identity_and_events_wp_id1.md`](identity_and_events_wp_id1.md). Companion handoff for Home Assistant (to be written by the
`ha-linkerlabs` session): `ha-linkerlabs/docs/setup_state_handoff.md`.
Rules that apply: `fputs`/`snprintf` only (nano-printf 256 B), no heap churn in the domain, no legacy or compatibility code (no
devices in the field; HA changes in lockstep and gates on `contract_version`), universal multi-brand dongle, no `git commit`
without an explicit request, Python tooling standard library only.

## 1. Domain Identity & Bounded Context

| Attribute | Specification |
| :--- | :--- |
| **Module Name** | `SetupStateManager` (plus the pure helpers `setup_state_from_record`, `is_factory_reset_confirmed`) |
| **Header / Source** | `components/openhvac_core/modules/setup/setup_state.{h,cpp}` (new directory) |
| **Domain Scope** | Onboarding bookkeeping: has Home Assistant finished setting this unit up |
| **Mediator Accessor** | `core.setup_state()` (not `setup()`, which is `Component::setup()`); service entry points `OpenHVACCore::complete_setup()` and `OpenHVACCore::request_factory_reset(confirm, scope)` |
| **Primary Consumers** | Home Assistant (`complete_setup`, `factory_reset`, `device_boot.setup_state`), `TelemetryDispatcher` (`system` slice), `EventDispatcher` (`setup_state_changed`) |

### 1.1 Purpose

A unit leaves the factory flashed with the Mitsubishi image and no Wi-Fi. Home Assistant needs one durable bit that says
whether the customer's onboarding already happened, so it knows whether to raise the onboarding flow. The flag is
**advisory**: it never gates the HVAC driver, the UART, Wi-Fi or any other behaviour (decision D2). The package also gives the
owner a way back to the factory state (`factory_reset`).

### 1.2 Boundaries

- **Owns:** the NVS namespace `ohv_setup` and its single key, the in-RAM cached state, the `complete_setup` and `factory_reset`
  services, the `setup_state_changed` event, the ordered erase plan of the reset.
- **Delegates:** the recipe (`BusMonitor`, namespace `hvac_cfg`: this module only asks for the namespace to be erased); Wi-Fi
  credentials (ESPHome preferences: this module only erases their namespace); OTA state, brand and firmware history
  (`SystemLifecycle`, `FirmwareHistory`: untouched, see §4.2); what HA does with the state (onboarding UI, brand switch).
- **Never:** blocks or alters HVAC traffic, writes from `loop()`, writes the flag from any path other than `complete_setup` (the reset
  only erases it),
  calls `nvs_flash_erase()` or `global_preferences->reset()` (§3.3).

## 2. Decisions (owner, 2026-12-01, from the design discussion)

| # | Decision |
| :---: | :--- |
| D1 | The flag lives in NVS in its own namespace `ohv_setup`, in the same `nvs` partition. NOT in `hvac_cfg`: `reset_hvac_config` and the brand-switch commit run `nvs_erase_all` on that namespace and would silently un-configure the unit. |
| D2 | **No lock.** The HVAC driver, UART and bus behave exactly as today whatever the state. (A TX lock behind the flag was weighed and rejected: boards ship with the right brand harness, Mitsubishi has no known polarity variant, a lock breaks the jig functional stage and DIY users.) |
| D3 | Storage is the **positive** state. Key present with the magic value = `configured`; anything else (namespace or key absent, wrong value, NVS unreadable) = `virgin`. A fresh or erased NVS is therefore virgin with no factory step, and every failure mode fails to `virgin`. |
| D4 | Write-once: `complete_setup` writes only on the `virgin` to `configured` transition. If already `configured` it does not touch flash. Nothing else ever writes the key. |
| D5 | All dongles ship preflashed with the Mitsubishi image. Flow: HA discovers the unit, runs the onboarding, downloads and flashes the right brand by OTA if it is not Mitsubishi, waits for the new image to be **committed**, then calls `complete_setup`. |
| D6 | `factory_reset` has two scopes (owner, 2026-12-01). **`setup`** ("re-onboard"): erases the flag and the HVAC recipe, keeps Wi-Fi, no restart, the unit stays reachable. **`full`** ("factory"): additionally erases the customer Wi-Fi credentials and the other ESPHome preferences, then restarts; the unit is offline until reconnected through its setup AP. Both keep identity, the installed firmware and brand, and the firmware history. |
| D7 | The reset has no physical trigger and no API authentication in this package (private LAN). It does need a `confirm` argument against accidents. API encryption, OTA password and the ESPHome `provisioning` component are a separate security work-package (open). |
| D8 | No compile-time option. DIY builds run the same code; a DIY unit that never meets HA-LinkerLabs simply stays `virgin`, which changes nothing on the device. |
| D9 | The `system` telemetry slice also reports NVS usage (`nvs_used`, `nvs_free`, `nvs_total`, `nvs_ns`), read on demand when the slice is requested and once per 10 s health window for the console health box (a `NVS` line after `Frag`), never per loop tick and not in `device_boot` (§6.3). It lets the bench and HA see how full the partition really is. |

## 3. Architecture & State Model

### 3.1 Components

```mermaid
classDiagram
    class SetupStateManager {
        -SetupState state_
        +setup() void
        +get_state() SetupState
        +complete() SetupCompleteResult
        +factory_reset(scope, sink) FactoryResetResult
    }
    class SetupStore {
        <<interface>>
        +read(value) bool
        +write(value) bool
        +erase() bool
    }
    class NvsSetupStore
    class ResetSink {
        <<interface>>
        +erase_hvac_cfg() bool
        +erase_esphome_prefs() bool
    }
    class OpenHVACCore {
        +setup_state() SetupStateManager
        +complete_setup() void
        +request_factory_reset(confirm, scope) void
    }
    class EventDispatcher
    SetupStateManager --> SetupStore : persists
    NvsSetupStore ..|> SetupStore
    SetupStateManager --> ResetSink : ordered erase
    OpenHVACCore --> SetupStateManager
    SetupStateManager ..> EventDispatcher : setup_state_changed
```

`SetupStore` and `ResetSink` are the host-test seams (same pattern as `HvacRecipeStore`); `NvsSetupStore` and the NVS-backed
`ResetSink` are `USE_ESP32` code and no-ops on the host.

### 3.2 State machine

```mermaid
stateDiagram-v2
    [*] --> VIRGIN : boot, key absent or invalid
    [*] --> SET_UP : boot, key == 0xA5
    VIRGIN --> SET_UP : complete_setup, NVS write ok
    VIRGIN --> VIRGIN : complete_setup, NVS write failed (persisted=false)
    SET_UP --> SET_UP : complete_setup (no write, changed=false)
    SET_UP --> VIRGIN : factory_reset scope=setup (no restart) or scope=full (then restart)
    VIRGIN --> VIRGIN : factory_reset (idempotent, still erases the recipe, and Wi-Fi for scope=full)
```

| State | Entry | Meaning for HA |
| :--- | :--- | :--- |
| `virgin` | key absent, wrong value, or NVS unreadable | Raise the onboarding flow |
| `configured` | key present and equal to `0xA5` | Setup finished; no onboarding |

The state is read once in `setup()` and cached; the key is read nowhere else.

### 3.3 Storage and the reset mechanism (verified in the image `ghcr.io/esphome/esphome:2026.10.2`, 2026-12-01)

| Store | Namespace / key | Content | Reset behaviour |
| :--- | :--- | :--- | :--- |
| Setup flag (new) | `ohv_setup` / `done` (`u8`) | `0xA5` = configured | erased |
| HVAC recipe | `hvac_cfg` / `recipe` | 32-byte record | erased (`nvs_erase_all` of the namespace) |
| ESPHome preferences incl. Wi-Fi | `esphome` / hashed keys | Wi-Fi SSID and password: `make_preference<SavedWifiSettings>(88491487, true)` when the YAML has no `sta` (our case) | erased for scope `full` only (`nvs_erase_all` of the namespace) |
| Firmware history | `fw_history` / `last_sha` | u64 | **kept** |
| `factory_data`, eFuse, `otadata`, OTA slots | not NVS | identity, running image | **kept** |

Why not ESPHome's own reset: `ESP32Preferences::reset()` calls `nvs_flash_deinit(); nvs_flash_erase();`, which wipes the **whole**
`nvs` partition, including `fw_history` and `hvac_cfg`. It would also break the README promise that the supervisor never calls
`nvs_flash_erase()`. Why not `save_wifi_sta("", "")`: an empty saved SSID still loads as a station entry (`has_sta()` becomes true),
which is unverified behaviour on the setup-AP path. Erasing the `esphome` namespace removes the saved credentials cleanly and the
board comes up in its setup AP. A unit with Wi-Fi hard-coded in its YAML (DIY) is not affected by that part, as ESPHome documents.

## 4. Mechanics

### 4.1 `complete_setup`

1. State `configured`: log one line (`setup already complete, no write`), emit `setup_state_changed` with `changed=false`, return.
2. State `virgin`: `nvs_open("ohv_setup", READWRITE)`, `nvs_set_u8("done", 0xA5)`, `nvs_commit`, close. On success set the cached
   state to `configured`, emit `changed=true persisted=true`. On any failure leave the cached state `virgin`, log, emit
   `changed=false persisted=false` (fail closed; HA may call again).
3. Called from the main loop (service), never blocks beyond the single commit.

### 4.2 `factory_reset(confirm, scope)`

| Scope | Erases | Keeps | Restart | Reachable afterwards |
| :--- | :--- | :--- | :--- | :--- |
| `setup` (re-onboard) | the flag, the HVAC recipe | Wi-Fi, ESPHome preferences, identity, brand, history | **no** | yes, HA re-runs the onboarding at once |
| `full` (factory) | the flag, the recipe, the `esphome` namespace (customer Wi-Fi and the other ESPHome preferences) | identity, brand, history | yes, after 1 s | no, until Wi-Fi is entered through the setup AP |

Guards, checked in this order, each a silent refusal with one log line (same pattern as a rejected `apply_hvac_recipe`):
1. `confirm` must equal exactly `FACTORY_RESET` (`is_factory_reset_confirmed`).
2. `scope` must be exactly `setup` or `full` (`parse_factory_reset_scope`); anything else is refused. There is no default scope.
3. Scope `full` only: the running image must not be on OTA probation (`snap.lifecycle.ota_trial && !snap.lifecycle.boot_stable`, the same
   expression as `device_boot.trial_active`): erasing Wi-Fi during a trial would corrupt the Wi-Fi gate verdict. HA already knows
   `trial_active` and disables the full reset, as for `rollback_boot_slot`. Scope `setup` is allowed during a trial (it touches no Wi-Fi
   and `apply_hvac_recipe` is allowed then too).

Ordered plan, aborting at the first failed step (event `persisted=false`, no restart):
1. erase `ohv_setup` (the flag) and set the cached state to `virgin`,
2. reset the HVAC recipe: the existing `BusMonitor::reset_config()` (erases `hvac_cfg`, applies the compiled base live, emits
   `recipe_changed source=reset`); the NVS-backed `ResetSink::erase_hvac_cfg()` is wired to it, so the live UART matches the stored state,
3. scope `full` only: erase the `esphome` namespace (Wi-Fi last),
4. emit `setup_state_changed state=virgin source=reset_setup|reset_full changed=true persisted=true` (best effort),
5. scope `full` only: restart after 1000 ms (`set_timeout`) with `esp_restart()` after a console flush (the path the slot swap uses; `ESP_RST_SW` is not counted as an unstable
   boot). Not `App.safe_reboot()`: its preference sync would write pending ESPHome preferences back into the namespace just erased.

**Why this order.** The flag goes first and Wi-Fi last. A power cut in the middle leaves a board that is already `virgin` but still
reachable (credentials intact), so HA can simply send the reset again. The opposite order could leave a `configured` board with no
Wi-Fi that HA can no longer reach. The authoritative signal for HA is the next `device_boot` (`setup_state=virgin`), not the event,
which can be lost to the restart.

### 4.3 What the board does afterwards

- Scope `setup`: it keeps running on its Wi-Fi with the compiled recipe and `setup_state=virgin`; HA sees the event and can start the
  onboarding immediately. The installed brand is unchanged.
- Scope `full`: it boots with no saved Wi-Fi: the setup AP and captive portal (`OpenHVAC <MAC6> Setup`) come up, mDNS `_linkerlabs`
  follows once on the network, and `device_boot` reports `setup_state=virgin`, `kind=none` (the history key survived, so the boot is
  not a `first_install`). The installed brand is unchanged.

In both cases going to another brand is an ordinary OTA from HA.

### 4.4 Sequences

```mermaid
sequenceDiagram
    autonumber
    participant HA as Home Assistant
    participant Dev as OpenHVAC (Mitsubishi image)
    HA->>Dev: connect
    Dev-->>HA: device_boot (setup_state=virgin, brand=mitsubishi)
    Note over HA: raise onboarding; user picks brand
    opt brand is not mitsubishi
        HA->>Dev: OTA of the chosen brand image
        Dev-->>HA: device_boot (kind=brand_switch, trial_active=true)
        Dev-->>HA: flash_stability_sealed (image committed)
    end
    HA->>Dev: complete_setup
    Dev-->>HA: setup_state_changed (state=configured, changed=true, persisted=true)
```

HA must call `complete_setup` only after the new image is committed. If it wrote the flag first and the trial then rolled back,
the unit would be `configured` while still running the old brand.

```mermaid
sequenceDiagram
    autonumber
    participant HA as Home Assistant
    participant Dev as OpenHVAC
    HA->>Dev: factory_reset(confirm="FACTORY_RESET", scope="full")
    Dev->>Dev: guards (confirm, scope, no OTA trial for full)
    Dev->>Dev: erase ohv_setup, reset recipe, erase esphome (Wi-Fi last)
    Dev-->>HA: setup_state_changed (virgin, reset_full)
    Dev->>Dev: restart after 1 s
    Note over Dev: setup AP up, no Wi-Fi (scope setup: no Wi-Fi erase, no restart)
```

## 5. Hardware & Memory Constraints

| Constraint | Budget / Value | Rationale & enforcement |
| :--- | :--- | :--- |
| **Execution context** | Main loop; the services run on the API task callback | One NVS open/commit per call; no loops |
| **Stack allocation** | small structs only | No `printf` of long strings; `snprintf` into known buffers, `fputs` for console |
| **Heap** | none in steady state | One `u8` cached state; no `std::string` kept |
| **NVS / flash writes** | one 1-byte write per unit lifetime (plus one per reset cycle) | Never from `loop()`; idempotent `complete_setup` (D4) |
| **RTC memory** | not used | The state must survive power loss, so it is NVS, not RTC |
| **Interrupt context** | unsafe | NVS calls |
| **`EventPayload` capacity** | `KvPayload<48>` | `device_boot` goes from 47 to **48** keys: the capacity is then exhausted. A test pins the maximum; the next addition must raise the capacity |

## 6. Public API & YAML Integration

### 6.1 C++

```cpp
enum class SetupState : uint8_t { VIRGIN = 0, SET_UP = 1 };
static constexpr uint8_t SETUP_DONE_MAGIC = 0xA5;

// Pure, host-testable
SetupState setup_state_from_record(bool read_ok, uint8_t value);   // true && 0xA5 -> SET_UP, else VIRGIN
bool is_factory_reset_confirmed(const char *confirm);              // exact "FACTORY_RESET"
enum class FactoryResetScope : uint8_t { SETUP, FULL, INVALID };
FactoryResetScope parse_factory_reset_scope(const char *scope);    // exact "setup" | "full", else INVALID
const char *setup_state_name(SetupState s);                        // "virgin" | "configured"

class SetupStore { /* read(uint8_t&), write(uint8_t), erase() */ };
class ResetSink  { /* erase_hvac_cfg(), erase_esphome_prefs(); the flag itself is erased through the SetupStore */ };

class SetupStateManager {
 public:
  static constexpr const char *NAMESPACE = "ohv_setup";   // must differ from hvac_cfg, fw_history, esphome
  static constexpr const char *KEY_DONE  = "done";
  void setup();                                           // read once, cache
  SetupState get_state() const;
  SetupCompleteResult complete();                         // {changed, persisted}
  FactoryResetResult factory_reset(FactoryResetScope scope, ResetSink &sink);  // ordered plan; the caller checked the guards
};

// OpenHVACCore
SetupStateManager &setup_state();
void complete_setup();                                    // writes once, answers with setup_state_changed
void request_factory_reset(const std::string &confirm, const std::string &scope);  // guards, plan, event, restart (full only)
```

### 6.2 Services (`yaml/services/common.yaml`)

```yaml
    - service: complete_setup
      then:
        # Home Assistant calls this once, after the onboarding finished (and, when it switched the brand, after the new
        # image was committed). Idempotent: no flash write when the unit is already configured.
        - lambda: 'id(core_system)->complete_setup();'
    - service: factory_reset
      variables:
        confirm: string
        scope: string
      then:
        # confirm must be "FACTORY_RESET"; scope must be "setup" or "full" (no default).
        # setup: erases the setup flag and the HVAC recipe, keeps Wi-Fi, no restart.
        # full:  also erases the Wi-Fi credentials, then restarts; refused (log only) while the image is on OTA probation.
        - lambda: 'id(core_system)->request_factory_reset(confirm, scope);'
```

### 6.3 Telemetry and events

| Item | Change |
| :--- | :--- |
| `device_boot` | new key `setup_state` (`virgin` / `configured`), written by a new shared group `write_setup_state` in `field_groups.h`; 33 to 48 keys |
| `request_telemetry` `system` | new key `setup_state` (same writer) and the NVS statistics `[nvs_used]`, `[nvs_free]`, `[nvs_total]` (entries of 32 B in the default `nvs` partition) and `[nvs_ns]` (namespace count), from `nvs_get_stats(nullptr, &stats)`, all omitted when the call fails or on the host. Budget stays 512 B (about 60 B added). Source: a small `NvsStatsSource` seam read by `TelemetryDispatcher::populate_response` for this subpath only; it is NOT part of `PlatformSnapshot` (keeps `sizeof < 512`, and `device_boot` never pays for it). Writer: `write_nvs_stats` in `field_groups.h` |
| `static`, `identity`, `live`, `ota`, `power`, `bus`, `history` | unchanged |
| event `setup_state_changed` (new, immediate, checked delivery) | `state`, `source` (`complete` \| `reset_setup` \| `reset_full`), `changed` (bool), `persisted` (bool); wire types `changed` and `persisted` are `bool`. A `reset_setup` also produces the existing `recipe_changed source=reset` (the recipe reset reuses `BusMonitor::reset_config()`) |
| `contract_version` | 2 to **3** (HA gates the onboarding feature on it) |

## 7. Contract and documentation changes (to be applied by the implementer)

- `contract/ha_contract.json`: services `complete_setup` and `factory_reset` (`confirm: string`, `scope: string`); `device_boot` and `system` key
  `setup_state`; event `setup_state_changed` with its keys, wire types and the value lists (`state`, `source`);
  `HA_CONTRACT_VERSION` 3 in `openhvac_config.h` and the JSON together (`tests/test_ha_contract.py` enforces it).
- `docs/indepth/ha_interface_reference.md` (services table, `system` slice, `device_boot` key list and count, events, contract
  version), `events_and_status_led.md` (event catalogue), `storage_and_partitions.md` (§2 table row for `ohv_setup`; **fix the
  phantom `reset_defaults()` and `HvacConfigManager::save()` mentions in the `hvac_cfg` row**; §6), `hvac_bus_monitor_and_recipes.md`
  (one sentence: the setup flag is in a different namespace and is not touched by `reset_config()` or the brand-switch erase),
  `docs/README.md` (new spec row and a glossary entry "Setup state").
- `README.md`: the lines claiming Wi-Fi settings and keys are "NEVER erased" (overview bullet, "Your Settings Are NEVER Erased",
  the storage map, §3 "Non-Destructive Storage") must say: never erased by updates, rollbacks or brand switches; erased only by an
  explicit, confirmed `factory_reset`. The statement that the supervisor never calls `nvs_flash_erase()` stays true.
- Per `docs/README.md` §5, once implemented fold this document into the module specs and delete it.

## 8. Companion work outside this repository (described here, NOT applied)

- **`openhvac-factory-jig`**: nothing to add (corrected 2026-12-01). The merged `factory.bin` spans `0x0` to `0x110080`, so it contains the
  `nvs` region (`0x9000` to `0xE000`) as all `0xFF`; `esptool write_flash 0x0` therefore erases and overwrites the NVS, and a factory-flashed
  or re-flashed unit is `virgin` with no customer Wi-Fi (verified on `dist/mitsubishi/...factory.bin`). The one exception is the jig's own
  `preserve_nvs` recovery option (`flash_assembler.py` backs the NVS up in RAM and splices it back): it keeps the Wi-Fi AND the setup flag on
  purpose. **Never `erase_flash`**: it wipes `factory_data` at `0x3FF000`.
- **`ha-linkerlabs`**: drift to verify, `ha-linkerlabs/scripts/reset_device.py` (a stale dev-only tool: it also mentions `factory_cal` at `0xf000`) uses `PARTITION_NVS_SIZE = 0x4000` in
  `dev_config.py` while the `nvs` partition is `0x5000`, so the last 4 KB page survives. HA onboarding: raise the flow when `contract_version >= 3` and `setup_state=virgin`;
  call `complete_setup` after the commit event (D5); on every adoption of a unit that is `virgin` (including DIY) finish with
  `complete_setup`; offer two actions: "Re-run setup" (`scope=setup`, the unit stays online, start the onboarding on the
  `setup_state_changed` event) and "Factory reset" (`scope=full`, warn that the unit goes offline until Wi-Fi is entered through its
  setup AP; disable it while `trial_active`); expect `device_boot` with `setup_state=virgin` after either.
- **`openhvac-production`** (firmware session scope): no code. `openhvac-production/docs/manufacturing.md` step 3 gets a note that flashing `factory.bin` overwrites
  the NVS (so a shipped unit is `virgin`), that `preserve_nvs` is the exception, and the `erase_flash` warning. The release pipeline does not change.
  Open question for the owner, unrelated to this package: `nvs_generator.py` (the legacy `--nvs` identity generator, see
  `storage_and_partitions.md` §6) is still referenced by `manufacturing.md`.

**Ownership of this package (owner, 2026-12-01):** the firmware session implements `openhvac-firmware` and the `openhvac-production`
documentation above. The `ha-linkerlabs` code and the jig (`openhvac-factory-jig`) are done by their own sessions from the handoffs.

## 9. Implementation order (each step builds and passes `python build.py --test`)

1. Pure helpers, `SetupStore` / `ResetSink` seams, `SetupStateManager` with fakes, tests (no hardware code yet).
2. `NvsSetupStore` and the NVS-backed `ResetSink` (`nvs_open` + `nvs_erase_all` per namespace, `nvs_erase_key` for the flag).
3. `OpenHVACCore` wiring: member, `setup()` call in `wire_subsystems()`, `request_factory_reset` with its three guards and the
   delayed restart; `PlatformSnapshot` gets the cached state (keep `static_assert(sizeof < 512)`).
4. `field_groups.h` writer, `device_boot` and `system` slice, event type and payload, `EventDispatcher` dispatch.
5. Services in `common.yaml`; `HA_CONTRACT_VERSION` 3; `contract/ha_contract.json`; contract test.
6. Docs of §7. 7. Docker build of the Mitsubishi target, then board acceptance (§11).

## 10. Tests to add

C++ (`tests/cpp/test_setup_state.cpp`, fakes for both seams):
- `setup_state_from_record`: read failure, value 0, value 1, `0xA5`, `0xFF` -> only `0xA5` is `SET_UP`.
- `complete()`: virgin -> exactly one write and `changed=true`; second call -> zero writes and `changed=false`; write failure ->
  state stays `virgin`, `persisted=false`; a store that reports a garbage value is treated as `virgin` and may be overwritten.
- `factory_reset` scope `full`: erase order is flag, recipe, `esphome`; abort at the first failure leaves the later steps unexecuted and
  reports `persisted=false`; from `virgin` it still erases recipe and Wi-Fi.
- `factory_reset` scope `setup`: flag and recipe erased, **the `esphome` erase is never called**, no restart requested; allowed while an
  OTA trial is active; scope `full` is refused while an OTA trial is active (nothing erased).
- `parse_factory_reset_scope`: exact `setup` and `full` only (empty, upper case, null, `"all"` -> `INVALID`, refused with nothing erased).
- `is_factory_reset_confirmed`: exact match only (empty, lower case, trailing space, null pointer all refused).
- Namespace isolation: `SetupStateManager::NAMESPACE` differs from `HvacConfigManager::NAMESPACE`, `FirmwareHistory::NAMESPACE`
  and `"esphome"`; the recipe store's `erase()` and `reset_config()` never reach the setup store (separate fakes, call counts).
- `device_boot` writer: contains `setup_state` and has 48 keys at most (pins the `KvPayload<48>` capacity); `system` slice stays
  under 512 B with every conditional key present.
- `write_nvs_stats`: a failed read writes none of the four keys; a good read writes all four; the slice is built without calling the
  source for any other subpath.

Python: `tests/test_ha_contract.py` (services, `setup_state` keys, `setup_state_changed` payload and wire types, version 3).

## 11. Board acceptance (bench board, Mitsubishi image, HA connected)

1. Update the bench board by OTA: it has no `ohv_setup` key, so `device_boot.setup_state=virgin` already, same in `system`; no erase is needed. (A
   clean slate with no Wi-Fi comes from flashing `factory.bin`, which overwrites the NVS; never `erase_flash`.)
2. `complete_setup`: event `changed=true persisted=true`; power cycle: `configured`.
3. `complete_setup` again: `changed=false`, log `no write`; no NVS write (check the log, and the flash write counter if available).
4. `apply_hvac_recipe`, `reset_hvac_config`, and a Mitsubishi to Daikin to Mitsubishi brand switch through commit: the flag survives each.
5. `factory_reset` with a wrong `confirm` or an unknown `scope`: nothing changes.
6. `factory_reset scope=setup` after applying a recipe: the unit does not restart and stays on Wi-Fi, `setup_state=virgin`, the recipe is
   back to the compiled base (`recipe_changed source=reset` plus `setup_state_changed source=reset_setup`), then `complete_setup` works again.
7. `factory_reset scope=full`: restart after about 1 s, setup AP up, Wi-Fi gone, recipe gone, `setup_state=virgin`, `kind=none`
   (history key intact), same brand and slot, `factory_data` identity unchanged, the unstable-boot counter not incremented when the
   unit had been up for more than 30 s.
8. `factory_reset scope=full` during an OTA trial: refused, nothing erased.
9. Optional: cut power between the flag erase and the Wi-Fi erase (fault injection): the unit is `virgin` and still reachable.
10. `request_telemetry system` shows `nvs_used + nvs_free <= nvs_total`, `nvs_ns >= 3` (`esphome`, `hvac_cfg`, `fw_history`; plus `ohv_setup`
    once set) and the real fill; record the numbers in the bench report. `complete_setup` raises `nvs_used` by a couple of entries
    (the namespace entry and the item) and the second call raises it by none.

## 12. Known Decoupling Opportunities & Risks

- `EventPayload` capacity is exhausted by this package (§5); the next `device_boot` addition must raise it and re-measure the transient heap.
- The reset depends on ESPHome internals (`esphome` namespace holds the Wi-Fi preference). It was verified for 2026.10.2; re-check on
  every ESPHome bump (one host-visible constant and the acceptance test 7 are enough).
- A unit whose only network is hard-coded in YAML keeps that Wi-Fi after a reset (DIY, documented).
- Without API encryption any LAN client can call `factory_reset` with the public token. Accepted for now (D7); tracked as a separate
  security work-package together with the OTA password and the ESPHome `provisioning` component.
- `complete_setup` has no return value; HA relies on the `setup_state_changed` event and, as a fallback, the next `device_boot`.
- If a TX lock is ever wanted, this package already provides the signal; it would still need the bus verdict, a probe mode and a jig
  unlock (see the design discussion of 2026-12-01).

## 13. Implementation notes (2026-12-01): where the code differs from the text above

- **Accessor name.** `core.setup_state()`; the YAML calls `id(core_system)->complete_setup()` and `request_factory_reset(confirm, scope)` on the
  core, because both must also emit `setup_state_changed`, which `SetupStateManager` does not know about (no dispatcher dependency).
- **`ResetSink`** has two methods (`erase_hvac_cfg`, `erase_esphome_prefs`); the flag is erased through the manager's own `SetupStore`.
  `FactoryResetResult` also carries `flag_erased` (the `changed` of the event: true as soon as step 1 succeeded, even if a later step failed).
- **`BusMonitor::reset_config()` now returns `bool`** (the erase succeeded); the core's reset sink uses it. YAML and tests that ignore it are unchanged.
- **`nvs_erase_namespace(ns)`** (setup_state.cpp) is the only NVS erase helper of the reset: `nvs_open` + `nvs_erase_all` + `nvs_commit`. The setup
  flag is removed with `nvs_erase_key`, so the `ohv_setup` namespace itself stays and an absent key counts as erased.
- **NVS statistics** come from `modules/utils/nvs_stats.h` (`read_nvs_stats()`, `nvs_get_stats(nullptr, ...)`), called inside
  `SystemTelemetrySlice::capture` only; a host build returns `valid=false`, so the four keys are simply absent in host tests.
- **Contract test hooks.** `tests/test_ha_contract.py` reads `setup_state_name` / `setup_source_name` as value producers, checks the namespace
  isolation and the new surface; the `device_boot` full payload is exactly 48 keys (capacity), the minimal one 34.
- **Not covered by the host tests** (ESP32-only code in `openhvac_core.cpp` and the NVS-backed store): checked by the Docker compile and by
  the board acceptance of section 11.
- **Handlers extracted (2026-12-01, after the audit).** `complete_setup`, `request_factory_reset` and the slot swap moved from `OpenHVACCore` into
  `CoreCommands` (`modules/commands/core_commands.{h,cpp}`); the core only binds the ports in `wire_subsystems()` and forwards (YAML unchanged).
  The factory-reset guards are the pure `check_factory_reset_request()` (confirm, scope, no OTA trial for `full`), and both setup handlers are now
  host-tested through injected ports (`tests/cpp/test_core_commands.cpp`: refusals erase nothing and emit nothing, scope `setup` never touches
  Wi-Fi nor restarts, scope `full` erases recipe then Wi-Fi, acknowledges BEFORE the restart is scheduled, failures never restart). The restart
  itself is a port: the core wires `esp_restart()` after a console flush; the slot-swap body is moved unchanged (still ESP32-only).
