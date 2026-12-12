# WP-ID-1: Device identity, `device_boot` and event contract v2

> **Note (2026-12-12):** the `factory_data_generator.py` named below was removed from production. Unsigned DIY blocks now come from
> `toolchain/factory_data.py` (`build.py --factory-data`); signed blocks come from the factory jig.

Status: **specified 2026-11-28; 1a done 2026-11-29; 1b (event contract v2) implemented 2026-11-29 (see section 12.7); 1c (identity) implemented 2026-11-29 (uncommitted, see section 12.8).** Firmware work-package for a coding agent. Follows `MODULE_TEMPLATE.md`
(sections 1 to 6; section 7 and 8 are the package-specific parts). Companion handoff for Home Assistant:
`ha-linkerlabs/docs/identity_and_events_handoff.md`. Inputs: `docs/notes/ha_integration_event_requests.md`,
`docs/indepth/device_authenticity_v2.md` §4, `docs/indepth/events_and_status_led.md`.
Rules that apply: `fputs`/`snprintf` only (nano-printf 256 B), no heap churn in the domain, no legacy or compatibility code
(no devices in the field; HA changes in lockstep and gates on `contract_version`), universal multi-brand dongle.

## 1. Domain Identity & Bounded Context

| Attribute | Specification |
| :--- | :--- |
| **Module(s)** | `EventDispatcher` (extended), new `FieldSink` writers (`modules/telemetry/field_groups.h`), new `KvPayload` (`modules/events/kv_payload.h`), `ChangeDetector` use in `OpenHVACCore` |
| **Domain scope** | Observability: what the board tells Home Assistant (events + telemetry) about identity, running image, recipe and bus verdict |
| **Primary consumer** | Home Assistant integration (`esphome.openhvac_event`, `request_telemetry`) |

### 1.1 Purpose
Replace HA's boot-time and verdict polling with events that carry the full facts, and make events and telemetry share ONE
writer per group of facts so they cannot drift. Deliver the authenticity stream (`id_block`) and enum display strings.

### 1.2 Boundaries
- **Owns:** the field writers, `KvPayload`, `boot_id`, the connect-edge detection and settle timer, the bus-status change
  detector, the contract (`contract/ha_contract.json`, bump to 2).
- **Delegates:** facts come from snapshots (`IdentitySnapshot`, `BusSnapshot`, `LifecycleSnapshot`, `FirmwareHistorySnapshot`);
  the device never verifies signatures (HA does); recipe logic stays in `BusMonitor`; verbose-debug state stays in
  `TelemetryStreamer`. Modules report to the dispatcher by callback, never by pointer to it.

## 2. Decisions (owner, final, 2026-11-28)

1. `device_boot` is sent on EVERY HA API client connect, with a random per-boot `boot_id` (RAM only). HA dedupes one-shot
   facts per (`mac`, `boot_id`). HA drops its post-connect `static` fetch, also after an HA restart.
2. `firmware_changed` is merged into `device_boot` (`kind` always present, `none` when nothing changed). `bus_connected` /
   `bus_disconnected` are replaced by `bus_status_changed`. `recipe_cleared` is replaced by `recipe_changed` (`source`).
   The old events are deleted, not kept. `contract_version` 1 -> 2.
3. HA request 1.6 (`wifi_quality_changed`) is skipped.
4. `verbose_debug` in `system` telemetry and `device_boot`, plus `verbose_debug_changed`; RAM only (false after every reboot).
5. Display strings `hw_sku_name`, `identity_source_name` in `device_boot` and the new `identity` subpath; numeric keys stay in `static`.
6. Authenticity: `id_block`, `key_id`, `mac`, `id_source` in `device_boot` and subpath `identity`; generator fix (§8.9).
7. `profile_mismatch`: `expected` renamed `newest_known`; `detected` unchanged.
8. Shared writers (`FieldSink`), fixed-size event payload, host test that keys match the contract.
9. (Addendum 2026-11-28 evening, see §12) Push-first OTA state: `device_boot` also carries the other-slot (`prev_*`) facts
   and the current OTA state; the other slot is inspected in `setup()`; one new event `trial_extended`; HA stops polling the
   `ota` and `history` slices on the normal OTA path. The settle delay of §5.2 is replaced by checked delivery (§12.4).

## 3. Event and telemetry catalogue

HA event name stays `esphome.openhvac_event`; every event carries `mac` and `event`. Policies: **per-connect** (rebuilt from
live state on every connect), **latched** (held until HA connects, once), **debounced**, **immediate**.

### 3.1 Events

| Event | Trigger | Policy | Keys (conditional in brackets) |
| :--- | :--- | :--- | :--- |
| `device_boot` (new) | HA API client connected and settled (§5.2) | per-connect, always first on a connection | see §4 |
| `bus_status_changed` (new, replaces `bus_connected`/`bus_disconnected`) | `bus_status` or `hvac_online` differs from the last one sent | debounced (1 s, latest wins) | `status` (`boot_grace`, `synced`, `cable_disconnected`, `polarity_inverted`, `noisy`, `parity_error`, `protocol_mismatch`), `previous` (last SENT status; equals `status` when only `hvac_online` changed), `hvac_online` (`true`/`false`), `latency_ms`, `[reason]` (`active`, `bus_silent`, `timeout`, `framing_fault`, or the status key) |
| `recipe_changed` (new, replaces `recipe_cleared`) | `source=service`: `apply_hvac_recipe`; `reset`: `reset_hvac_config`; `brand_switch`: saved recipe of another brand erased at the image commit | immediate for `service`/`reset`; latched for `brand_switch` | `source`, `recipe`, `recipe_src`, `recipe_ovr`, `uart_cfg`, `baud` (effective state after the change), `persisted` (`true` when the NVS write/erase succeeded) |
| `verbose_debug_changed` (new) | `TelemetryStreamer::set_verbose_debug` changed the value | immediate | `enabled` (`true`/`false`) |
| `profile_mismatch` (changed) | unknown (newer) board revision at boot | latched | `newest_known` (newest revision this firmware has a profile for), `detected` (the board's own revision); informational, board runs on the newest profile |
| `ota_rollback`, `flash_stability_sealed`, `ota_trial_started`, `safe_recovery_entered`, `safe_recovery_cleared`, `ota_slot_swap_initiated`, `slot_swap_refused`, `power_fault_triggered`, `power_fault_cleared`, `ota_rejected` | unchanged | unchanged | unchanged (`ota_rejected` already carries `reason`, `found_brand`, `running_brand`, `after_reboot`) |

**Removed (no replacement path):** `firmware_changed`, `bus_connected`, `bus_disconnected`, `recipe_cleared`.

Semantics worth stating:
- `recipe_changed source=service|reset`: the UART was reconfigured (`BusMonitor::apply_live`). Whether the AC answers is
  reported by `bus_status_changed`. There is NO captive-portal recipe route; the only routes are the three sources.
- `recipe_changed source=brand_switch`: the erased record was never applied (brand tag mismatch), so the effective recipe
  does NOT change and the UART is not reconfigured. It is informational ("a saved recipe of the previous brand was discarded").
- A rejected `apply_hvac_recipe` (validation failure) emits nothing (log only); HA times out. `persisted=false` covers a
  failed NVS write after a successful live apply (the recipe is lost at the next reboot).
- `verbose_debug_changed`: the only setter is `TelemetryStreamer::set_verbose_debug` (called from the `set_verbose_debug`
  service in `yaml/services/common.yaml`). `DiagServer` has no command path that changes it (verified by grep), so the
  "diagnostics TCP port" case does not exist today; any future path must call the same function.

### 3.2 Telemetry changes (`request_telemetry`)

| Subpath | Change |
| :--- | :--- |
| `identity` (new) | `board_name`, `board_rev`, `hw_sku_name`, `identity_status`, `identity_source_name`, `id_source` (numeric, same value as `identity_source`: 1 eFuse, 2 factory_data), `key_id`, `mac`, `[id_block]`. Budget 640 B (about 330 B used). |
| `system` | adds `verbose_debug` (bool) |
| `static` | unchanged (keeps numeric `hw_sku`, `identity_source`, `auth_sig` prefix; must stay under 640 B) |
| `history` | unchanged, including `recipe_cleared` (bool: this boot's commit erased a saved recipe) |
| others | unchanged |

`mac` is `system_info::get_mac_address()` (ESPHome `get_mac_address_pretty`, upper case, `AA:BB:CC:DD:EE:FF`; on ESP32 the
eFuse base MAC via `esp_efuse_mac_get_default`, `esp32/helpers.cpp:92-100` in 2026.10.2). It is exactly what the jig signs.
A host test must assert that the `identity` `mac`, the event `mac` and the signed MAC come from the same function.

## 4. `device_boot` payload

One flat map of strings. Booleans `true`/`false`, integers decimal.

| Key | Source / meaning | Example |
| :--- | :--- | :--- |
| `mac`, `event` | common | `88:F1:55:93:63:A8`, `device_boot` |
| `boot_id` | §5.1 | `9f3a1c07b2e4d658` |
| `contract_version`, `recipe_caps` | capabilities (bit0 LAYERED, bit1 UART_FORMAT) | `2`, `1` |
| `brand`, `firmware_version`, `commit`, `slot`, `official_build`, `build_time` | running image (`slot` = `ota_0`/`ota_1`; `build_time` unix s) | `mitsubishi`, `0.1.0-alpha.1`, `b707310`, `ota_0`, `true`, `1795900000` |
| `kind` | `none`, `first_install`, `update`, `downgrade`, `rebuild`, `brand_switch`, `rollback`, `revert` (fixed for the boot) | `none` |
| `[from_brand]`, `[from_version]`, `[from_commit]`, `[from_sha]` | only when `kind` is not `none`/`first_install` and the other slot held an OpenHVAC image | `hisense`, `0.1.0-alpha.1`, `f6c3774`, `a1b2c3d4e5f60718` |
| `board_name`, `board_rev`, `hw_sku_name`, `identity_status`, `identity_source_name` | identity strings (`hw_sku_name` = `BoardProfile::hw_sku`, `unknown` without a profile; `identity_source_name` one of `eFuse (locked)`, `Factory data`, `Unprovisioned`, `Unknown`; `identity_status` `signed` = signature field present, NOT verified) | `OpenHVAC Dongle`, `1.0`, `OH-ESP32-R10`, `signed`, `Factory data` |
| `id_source`, `key_id`, `[id_block]` | authenticity: numeric source, key id, 96-byte block as 192 lowercase hex (absent without a factory block) | `2`, `0`, `4856...` |
| `recipe`, `recipe_src`, `recipe_ovr`, `uart_cfg`, `baud` | effective recipe now | ``, `compiled`, `0`, `0`, `9600` |
| `reset_reason`, `boot_count` | why / how often it booted | `POWER_ON (Cold Boot)`, `14` |
| `verbose_debug` | RAM state | `false` |
| `bus_status`, `hvac_online` | current bus verdict (so HA needs no first poll) | `synced`, `true` |

Count: 29 unconditional keys, 5 conditional, 34 maximum. Wire size about 1.0 KB (worst case 1.1 KB: 34 pairs at roughly
30 B plus `id_block` 204 B). Everything not listed (`branch`, `hvac_integration`, `hvac_lib_version`, `mfg_batch`,
`adc_divider`, `v_cold_mv`, `v_post_rf_mv`, `auth_sig`, `rev_conflict`) stays in `static` for diagnostics and the support report.

ESPHome facts (2026.10.2, verified in the image): `fire_homeassistant_event(name, std::map)` builds a
`HomeassistantActionRequest` with one `StringRef` pair per entry (`api/custom_api_device.h:310-322`), so the map must live
until the call returns; there is no per-message key/value limit, only the API frame limit `MAX_MESSAGE_SIZE = 32768` on
ESP32 (`api/api_frame_helper.h:31`). Events are delivered only to clients that sent the action subscription
(`api_connection.cpp:2262`, flag `service_call_subscription`); otherwise the call returns and the server logs
`Home Assistant event ... dropped; client has not subscribed to actions (yet)` (`api_server.cpp:537-551`).
Transient heap per `device_boot` at the sink edge (map nodes about 100 B each, a few strings over the SSO size, the
`id_block` string, a 40-entry `FixedVector` and the encoded frame): estimated 5 to 7 KB for a few milliseconds, freed on return.
Measure `free_block` before/after on the board (acceptance test 3).

## 5. Mechanics

### 5.1 `boot_id` and HA dedupe
- 64-bit random, generated once per boot, lazily at the first connect edge (Wi-Fi is up, so `esp_random()` is hardware
  random): two `esp_random()` words, 16 lowercase hex chars, held in a 17-byte member of `OpenHVACCore`. Never stored in
  NVS/RTC; a reset, panic or OTA reboot always produces a new one.
- HA rule: on `device_boot`, if (`mac`, `boot_id`) is new, do the one-shot work (logbook entry when `kind` is not `none`,
  Revert/brand reconciliation, AC verdict check for `revert`/`rollback`/`brand_switch`) and persist the last `boot_id` per
  `mac`; if it was seen (reconnect, HA restart, Wi-Fi flap), only refresh live state. One stored value per `mac` suffices.

### 5.2 Connect edge and settle delay
`EventDispatcher::loop(now)` tracks the previous value of `is_api_connected()`. On the false -> true edge it records
`edge_ms`; once `now - edge_ms >= timeouts::DEVICE_BOOT_SETTLE_MS` (2000) and the connection is still up it (1) builds and
emits `device_boot`, (2) sets `session_ready_`, (3) flushes the latches. `session_ready_` clears when the connection drops.
Latch flushes and `dispatch_*` of latched events require `session_ready_` (today they only check `is_api_connected()`).
Why a settle delay: `is_api_connected()` tests `state_subscription` (`api_server.cpp:756`) but events need
`service_call_subscription`, which HA sets slightly later; an event fired in between is dropped silently while the latch
is already cleared. This is an existing race for all latched events; the delay fixes it for all of them. Tune on the board;
the warning above must never appear in the device log.

### 5.3 `FieldSink` (shared writers)
Compile-time concept, no virtuals, no heap. A sink provides:
```cpp
// Writers are templates `template <typename W> void write_x(const Snapshot &s, W &w)`; W must provide:
void put(const char *key, const char *val);      // JSON backend aliases the pointer, so val must outlive serialization
void put(const char *key, uint32_t v);  void put(const char *key, int32_t v);
void put(const char *key, uint16_t v);  void put(const char *key, uint8_t v);
void put(const char *key, bool v);
void put_ref(const char *key, const char *val);  // long value (id_block): stored by pointer, caller keeps it alive
```
Backends:
1. `BoundedJsonWriter<T, 640>` (existing). `put_ref` = its `const char *` put (ArduinoJson aliases the pointer).
2. `KvPayload<MAX_KEYS = 40>` (new, `modules/events/kv_payload.h`), fixed size:
```cpp
struct KvEntry { const char *key; const char *ref; char val[40]; };   // 48 B
template <size_t N> struct KvPayload {
  KvEntry e[N]; uint8_t count; bool overflow;
  void put(...);            // snprintf into val (<= 11 chars for ints); strings truncated to 39 chars
  void put_ref(...);        // ref set, val unused
  void clear();
};
```
Limits: 40 entries, key = string literal pointer (never copied), value 39 chars inline, longer values via `put_ref`.
On overflow (entry 41 or a truncated string) the payload sets `overflow`, drops the entry, and the dispatcher logs ONE
`ESP_LOGW` per boot; host tests assert no current event overflows (longest value today: `reset_reason` 31 chars).
It REPLACES `StaticEventPayload<N>` (`val[48]`, 8 entries on the STACK = 448 B per event, cannot hold `id_block`).
3. `KeyRecorder` (test only): records keys, used by the drift tests.

Writers (one function each, template on the sink, in `field_groups.h`; each group is written by exactly one function):

| Group | Keys | Used by |
| :--- | :--- | :--- |
| `write_identity_names` | `board_name`, `board_rev`, `hw_sku_name`, `identity_status`, `identity_source_name` | `device_boot`, `identity` |
| `write_authenticity` | `id_source`, `key_id`, `[id_block]` | `device_boot`, `identity` (`identity` adds `mac` itself; events already carry it) |
| `write_running_image` | `brand`, `firmware_version`, `commit`, `slot`, `official_build`, `build_time` | `device_boot` (`static` keeps its own: it has no `slot`) |
| `write_firmware_change` | `kind`, `[from_*]` | `device_boot` |
| `write_recipe_state` | `recipe`, `recipe_src`, `recipe_ovr`, `uart_cfg`, `baud` | `device_boot`, `recipe_changed`, `live`, `bus` (removes the duplicated lines) |
| `write_capabilities` | `recipe_caps`, `contract_version` | `device_boot`, `static` |
| `write_boot_facts` | `reset_reason`, `boot_count` | `device_boot`, `static` |

`IdentityTelemetrySlice` is currently an alias of `StaticTelemetrySlice` (`telemetry_dispatcher.h`, unused): delete the alias
and add the real `IdentityTelemetrySlice`. Enum strings: new pure functions `hw_sku_name(const IdentitySnapshot&)` and
`identity_source_name(uint8_t)` in `hardware_identity.h` (`HardwareIdentity::get_source_label()` keeps its banner strings).
`id_block` hex (193 B) is built once in `HardwareIdentity::resolve()` into a member; `BoardDescriptor` keeps the raw 96-byte
block (`factory_block[96]`, `has_factory_block`) so the hex covers header + body + signature exactly as stored, independent
of which source won the identity (`id_source` says which did).

### 5.4 Bus-status change detector
`OpenHVACCore::tick_bus_status(now)` runs at 1 Hz from `loop()`: reads `bus_monitor_.snapshot()` and builds
`BusStatusEvent{status key, hvac_online, latency_ms, reason}` (`reason` from `BusMonitor::get_link_event().reason`).
`operator==` compares `status` and `hvac_online` only (latency changes alone never emit). It feeds
`EgressDebouncer<BusStatusEvent>` (`timeouts::BUS_STATUS_DEBOUNCE_MS = 1000`, replaces `BUS_LINK_DEBOUNCE_MS`): leading
edge immediate, intermediate chatter absorbed, trailing state sent, bounce-back cancelled. The first sample after boot
only primes `last_sent_` (no event; `device_boot` carries the current verdict). `previous` = `last_sent_` (updated in the
emit callback). `boot_grace -> synced` is an ordinary transition. Delete `BusLinkEvent`, `set_link_callback`,
`notify_link_state_change`, the `hvac_online` -> `dispatch_bus_link` call, `bus_link_debouncer_` and the
`OpenHvacEventType::BUS_CONNECTED` / `BUS_DISCONNECTED` values.
`status` uses `bus_state_to_key()` only: the old `bus_status="timeout"` variant is gone (`reason=timeout` says it).

### 5.5 Sequence diagrams

```mermaid
sequenceDiagram
    autonumber
    participant HA as Home Assistant
    participant API as ESPHome API server
    participant ED as EventDispatcher
    participant Core as OpenHVACCore
    HA->>API: connect, subscribe states, subscribe actions
    loop each loop tick
        ED->>API: is_api_connected() (state_subscription)
    end
    Note over ED: false->true edge, record edge_ms
    ED->>ED: wait DEVICE_BOOT_SETTLE_MS (2 s)
    ED->>Core: fill_device_boot(KvPayload&) (provider callback)
    Core->>Core: boot_id (create once), snapshot(), write_* groups
    ED->>API: fire_homeassistant_event(device_boot, map)  [map built here only]
    ED->>ED: session_ready_ = true
    ED->>API: flush latches (rollback, sealed, trial, recovery, mismatch, ota_rejected, recipe_changed brand_switch)
    API->>HA: esphome.openhvac_event device_boot, then the latched events
    HA->>HA: dedupe on (mac, boot_id)
```

```mermaid
sequenceDiagram
    autonumber
    participant HA as Home Assistant
    participant Svc as apply_hvac_recipe service
    participant Bus as BusMonitor
    participant Core as OpenHVACCore
    participant ED as EventDispatcher
    HA->>Svc: apply_hvac_recipe(recipe, overrides, ...)
    Svc->>Bus: apply_recipe()
    Bus->>Bus: validate, merge, apply_live (UART reconfigured), NVS write
    Bus-->>Core: recipe_changed callback (source=service, persisted)
    Core->>ED: dispatch_recipe_changed(event + write_recipe_state)
    ED->>HA: recipe_changed (immediate)
    loop 1 Hz
        Core->>Bus: snapshot()
        Core->>ED: tick_bus_status (EgressDebouncer)
    end
    ED->>HA: bus_status_changed (status, previous, hvac_online, latency_ms, reason)
```

## 6. Hardware & Memory Constraints

| Constraint | Budget | Rationale |
| :--- | :--- | :--- |
| Execution context | main loop only; `device_boot` build < 2 ms | cooperative; never from ISR or another task (the shared payload member is not thread safe) |
| Stack | `fill_device_boot` locals < 200 B plus `PlatformSnapshot` (asserted < 512 B); NO payload on the stack | the payload is a member (`KvPayload<40>` = 1.9 KB static, shared by ALL events, replaces the 448 B stack payload of `emit()`) |
| `snprintf` | every call into a known buffer <= 40 B | nano-printf 256 B limit; strings go through `put`/`put_ref`, console output via `fputs` |
| Heap | domain: zero. Sink edge: transient 5 to 7 KB per `device_boot` (§4) | `std::map` only inside `EventDispatcher::emit_event` |
| Static RAM added | about 2.2 KB (`KvPayload`, `id_block` hex 193 B, `boot_id` 17 B, raw block 96 B, latches) | removed: 4 latch/debouncer members, the stack payload |
| 640 B telemetry budget | VERIFIED (§9 step 1): ESPHome 2026.10.2 `json::SerializationBuffer<STACK_SIZE = 640>` (`components/json/json_util.h:23`) keeps the serialized JSON on the stack only when `size + 1 <= 640` and otherwise does `new char[size + 1]` (`json_util.h:30-33`); `api.respond` serializes with it (`api/user_services.h:287`). So a subpath must serialize to <= 639 chars to stay off the heap. Our own budget stays 640 estimated bytes per subpath, enforced by tests; the writer estimate is conservative. |
| NVS/flash | no new writes | `boot_id` is RAM; `recipe_changed` only reports existing writes |

## 7. Public API (additions)

```cpp
// EventDispatcher
using DeviceBootProvider = std::function<void(KvPayload<40> &)>;
void set_device_boot_provider(DeviceBootProvider p);
void dispatch_bus_status(const BusStatusEvent &e, uint32_t now = 0);       // debounced
void dispatch_recipe_changed(const RecipeChangedEvent &e);                  // source decides immediate vs latched
void dispatch_verbose_debug_changed(bool enabled);                          // immediate
bool session_ready() const;
// BusMonitor
enum class RecipeChangeSource : uint8_t { SERVICE, RESET };
void set_recipe_changed_callback(std::function<void(RecipeChangeSource, bool persisted)> cb);
// TelemetryStreamer
void set_verbose_changed_callback(std::function<void(bool)> cb);
```
Removed: `dispatch_firmware_changed`, `dispatch_recipe_cleared`, `dispatch_bus_link`, `FirmwareChangedEvent`,
`RecipeClearedEvent`, `BusLinkEvent`, their latches, enum values and `populate_event_payload` overloads. The `emit()` path is
unified: `scratch_.clear(); put(mac); put(event); populate(...); emit_event(name, scratch_)`; the map is built only in
`emit_event` (sink edge). `EventSink` takes `const KvPayload<40>&`; tests copy it into a map for assertions.

Where each event is emitted: `device_boot` in `EventDispatcher::loop` via `OpenHVACCore::fill_device_boot`;
`bus_status_changed` `OpenHVACCore::tick_bus_status`; `recipe_changed` `BusMonitor::apply_recipe` / `reset_config` (after
`apply_live`, wired in `wire_subsystems`) and `OpenHVACCore::on_image_committed` (`brand_switch`, latched, replaces
`dispatch_recipe_cleared`); `verbose_debug_changed` `TelemetryStreamer::set_verbose_debug` (after the early return, so only real
changes); `profile_mismatch` `OpenHVACCore::dispatch_boot_verdicts` (rename only; `ProfileMismatchEvent{newest_known,detected}`).
The `firmware_changed` dispatch in `dispatch_boot_verdicts` is deleted; `boot_change_` feeds `write_firmware_change`.

## 8. Contract and documentation changes (described here, NOT applied)

### 8.1 `contract/ha_contract.json` diff
```jsonc
{
  "contract_version": 2,                                   // was 1
  "telemetry": {
    "identity": {                                          // new
      "keys": ["board_name", "board_rev", "hw_sku_name", "identity_status", "identity_source_name",
               "id_source", "key_id", "mac", "id_block"],
      "conditional": ["id_block"]
    },
    "system": { "keys": [ /* existing */ "verbose_debug" ] }   // add one key; static/history unchanged
  },
  "events": { "types": {
    // removed: bus_connected, bus_disconnected, firmware_changed, recipe_cleared
    "profile_mismatch": {"keys": ["newest_known", "detected"], "conditional": []},
    "device_boot": {
      "keys": ["boot_id", "contract_version", "recipe_caps", "brand", "firmware_version", "commit", "slot",
               "official_build", "build_time", "kind", "from_brand", "from_version", "from_commit", "from_sha",
               "board_name", "board_rev", "hw_sku_name", "identity_status", "identity_source_name",
               "id_source", "key_id", "id_block", "recipe", "recipe_src", "recipe_ovr", "uart_cfg", "baud",
               "reset_reason", "boot_count", "verbose_debug", "bus_status", "hvac_online"],
      "conditional": ["from_brand", "from_version", "from_commit", "from_sha", "id_block"]
    },
    "bus_status_changed": {"keys": ["status", "previous", "hvac_online", "latency_ms", "reason"],
                           "conditional": ["reason"]},
    "recipe_changed": {"keys": ["source", "recipe", "recipe_src", "recipe_ovr", "uart_cfg", "baud", "persisted"],
                       "conditional": []},
    "verbose_debug_changed": {"keys": ["enabled"], "conditional": []}
  } }
}
```
`HA_CONTRACT_VERSION` in `openhvac_config.h:22` becomes 2. `tests/test_ha_contract.py` parsers must read the new writer
file (`field_groups.h`: `w.put("key", ...)` lines, `if` blocks = conditional) and the new event payload functions.

### 8.2 Docs (the implementer updates them; another session owns `checkpoint.md` and the coverage matrix)
- `ha_interface_reference.md`: §2 add subpath `identity` and `system.verbose_debug`; §3 rewrite the event list (four new, four
  removed, `profile_mismatch` keys), add the `device_boot` table, `boot_id` rule and delivery policies; the `history`
  paragraph drops the `firmware_changed` and `recipe_cleared` event sentences (the history keys stay).
- `events_and_status_led.md` §2.2: catalogue and the new policy "per-connect"; class diagram (KvPayload, latches removed).
- `hardware_identity_and_provisioning.md`: format, who verifies, honest `identity_status`.
- `telemetry_and_diagnostics.md` and `device_authenticity_v2.md` (status line, §4 done), `architecture_audit_status.md` rows,
  `docs/notes/ha_integration_event_requests.md` header (answered by this package).
- `bounded_json_writer.h` comment: cite `json_util.h:23` and the 639-char rule.

### 8.3 Authenticity tasks (`device_authenticity_v2.md` §4)
`openhvac-production: openhvac_production/factory_data_generator.py`: unsigned writes 64 zero bytes (remove `hashlib.sha512(payload)` at line 119);
**Reduced by owner decision 2026-11-29:** the generator never signs and this repository gets no Ed25519 implementation (no
`ed25519_ref.py`, no `--mac`). It copies a given 64-byte signature unchanged; signing the 53-byte message
`b"OHVC-DEV-ID-MAC" + block[0:32] + mac(6)` is done by the jig (jig repo, `cryptography` package).

## 9. Implementation order (each step builds and passes `--test`)

> **Progress 2026-11-29:** steps 2, 3, 5, 6, 7, 8, 9 (and the 12.3 to 12.6 "with step 5" items) are DONE as WP-ID-1b, see section 12.7 for what was built and the deviations. Step 1 (limit citation) is done in `bounded_json_writer.h`; step 4 (identity strings, `id_block`, the `identity` subpath) and 10 belong to WP-ID-1c (only `verbose_debug` in `system` of step 4 landed in 1b); step 11 (board tests) follows both.

1. Re-confirm the 640 B limit (done in this spec, §6) and put the file:line citation in the `bounded_json_writer.h` comment.
2. `KvPayload` + `FieldSink` convention + `KeyRecorder`; unify `EventDispatcher::emit()` onto the member payload; migrate the
   existing events; delete `StaticEventPayload`. Tests stay green.
3. `field_groups.h` writers; make `static`/`live`/`bus` use `write_recipe_state`, `write_capabilities`, `write_boot_facts`;
   delete the `IdentityTelemetrySlice` alias.
4. Identity strings and `id_block`: `hw_sku_name`, `identity_source_name`, raw block in `BoardDescriptor`, hex in
   `HardwareIdentity`; telemetry subpath `identity`; `verbose_debug` in `system`.
5. `device_boot`: edge detector, settle delay, `session_ready_`, provider, `boot_id`; delete `firmware_changed` path.
6. `bus_status_changed` detector; delete `BusLinkEvent` path.
7. `recipe_changed` (BusMonitor callback, brand-switch latch); delete `recipe_cleared`.
8. `verbose_debug_changed`; `profile_mismatch` rename.
9. Contract, `HA_CONTRACT_VERSION`, Python drift test, docs (§8).
10. Generator fix (zeros when unsigned; no Ed25519 in this repository, see 8.3).
11. Board tests (§11), then the owner commits.

## 10. Tests to add

C++ host (`tests/cpp/test_wp_id1b.cpp` and `test_wp_id1c.cpp`, plus edits to `test_event_dispatcher.cpp`, `test_telemetry_dispatcher.cpp`):
- every writer: keys emitted through `BoundedJsonWriter` (mock_json) equal keys emitted through `KvPayload` for the same input;
- `device_boot` keys (full and minimal inputs) equal the contract list; max 34 keys, no overflow, longest values fit;
- `boot_id`: 16 hex chars, identical across two connects of one boot, different after `reset()`/new core;
- connect edge: no emit before the settle delay; `device_boot` precedes latched events; drop and reconnect re-sends
  `device_boot` with the same `boot_id`; latches are not flushed before `session_ready_`;
- `kind=none` has no `from_*`; `kind=update` has all four;
- `bus_status_changed`: leading edge, chatter absorbed, bounce-back cancelled, `previous` = last sent, only-`hvac_online`
  change emits, latency alone does not, first sample primes silently, `boot_grace -> synced` emits;
- `recipe_changed`: `service` and `reset` immediate with the new effective state, `brand_switch` latched until connect,
  `persisted=false` on a failing store (store seam exists), rejected request emits nothing;
- `verbose_debug_changed`: fires on change only, not on a repeated value; `system` slice carries `verbose_debug`;
- `KvPayload`: 41st entry sets `overflow`, string > 39 chars truncated, `put_ref` of 192 chars intact;
- `identity` slice: 640 B budget, `id_block` absent without a factory block, `mac` equals the event `mac`;
- `profile_mismatch` carries `newest_known`/`detected`;
- `static` still under 640 B; `PlatformSnapshot` still < 512 B.

Python: `test_ha_contract.py` (new parsers, version 2, removed events absent); `test_factory_data_generator.py` (unsigned =
64 zero bytes, firmware `has_signature` false; MAC-bound message is exactly 53 bytes; signature verifies with the reference
verifier; changing the MAC changes the signature); Ed25519 reference vs RFC 8032 vectors.

## 11. Board acceptance (mirrors HA handoff §4, adapted)

1. Power-cycle: HA shows brand, version, slot, hardware names within seconds; no `static` request in the HA log; device log
   shows `device_boot` sent, no "dropped; client has not subscribed" warning.
2. Restart HA (board keeps running): `device_boot` arrives again with the SAME `boot_id`; HA does not repeat a logbook entry;
   identity and verbose state are correct without any poll. Reboot the board: new `boot_id`.
3. Transient heap: `free_block_kb` before/after `device_boot` shows no lasting loss; no `printf buffer overflow`.
4. Unplug/replug the HVAC cable, provoke noise and parity: `bus_status_changed` arrives before any poll, once per change.
5. Apply a recipe from HA, then `reset_hvac_config`: `recipe_changed` (`service`, `reset`) with the new state; then
   `bus_status_changed` shows the AC verdict.
6. Hisense OTA with a saved Mitsubishi recipe: `device_boot kind=brand_switch` with `from_*`; after the commit
   `recipe_changed source=brand_switch`.
7. `set_verbose_debug` on, restart HA: still verbose; `verbose_debug_changed` on each change.
8. Trip and clear a power fault: unchanged `power_fault_*` events.
9. `identity` subpath returns `id_block` of 192 hex chars; HA verifies a jig-signed board and rejects the same block on another.
10. Two OTAs (onto and from the new firmware) per the OTA rule; HA gates on `contract_version`.

## 12. Addendum 2026-11-28 evening: push-first OTA state, and what the event-drop fix changes

Source: board test of WP-OTA-2c (HA support reports and activity log) and the owner's point that HA still polls (`history`
re-polled while `pending`, `ota` slice every 2 s during a trial, resync after an HA restart). Status: direction agreed by
the owner; open point at the end of §12.5.

### 12.1 What stays polled today, and why that is the defect
| Today HA polls | Cause | Replacement |
| :--- | :--- | :--- |
| `history` until `prev_status != pending` | the other-slot inspection ran 30 s (now 3 s) after Wi-Fi, after HA's first request | inspect in `setup()` (§12.2); `prev_*` ships in `device_boot` |
| `ota` slice about every 2 s during a trial | HA wants a countdown and the verdict | HA counts down locally from `probation_s` (already in `ota_trial_started`); verdict arrives as `flash_stability_sealed` / `ota_rollback` |
| `ota` slice after an HA restart mid-trial | `ota_trial_started` was consumed; `device_boot` has no trial fields | `device_boot` carries the current OTA state (§12.3) |
| `ota` / `history` slices keep stale values for omitted keys | HA merges slices; the firmware omits keys with no meaning | events and `device_boot` are whole facts; HA replaces state, never merges (HA handoff §10.1) |

### 12.2 Other slot inspected in `setup()`
Move `OtaSlotManager::inspect_inactive_slot()` (headers only: otadata state, app descriptor, 80-byte OpenHVAC descriptor) from
`OpenHVACCore::tick_other_slot_inspection` (3 s after the Wi-Fi RF sample, `OTHER_SLOT_SCAN_DELAY_MS`) to the boot path, before
the banner. Cost: a few flash reads (`detect_firmware_change` already does the same read in `setup()` when the image is new).
Stack: one `SlotInspectionResult` (about 400 B) on the 8 KB loop task, same budget as `read_other_slot_identity`. Effects: the
boot banner prints the real `Other Slot` line instead of `inspection pending`; `prev_status` is never `pending` after boot;
`tick_other_slot_inspection` and `OTHER_SLOT_SCAN_DELAY_MS` are deleted. Tests: `test_boot_banner.cpp:271` expects the pending
line and changes; add a test that the banner shows the inspected slot.

### 12.3 `device_boot` additions
| Key | Source / meaning | Example |
| :--- | :--- | :--- |
| `prev_slot`, `prev_status` | other slot label and `bootable` / `empty` / `invalid` / `condemned` (never `pending`) | `ota_1`, `bootable` |
| `[prev_brand]`, `[prev_version]`, `[prev_commit]`, `[prev_sha]`, `[prev_built]`, `[prev_official]` | only when the other slot holds an OpenHVAC image | `mitsubishi`, `0.1.0-alpha.6`, `36135aa-dirty`, `f358547db6a10904`, `1795885293`, `false` |
| `flash_status` | `verified` / `verifying` / `rolled_back` / `degraded` (same verdict as the `ota` slice) | `verifying` |
| `trial_active` | `true` while the running image is on probation | `true` |
| `[trial_remaining_s]` | only while `trial_active` | `17` |
| `[seal_reason]`, `[wifi_gate]` | only after the seal (reason) / while a Wi-Fi gate verdict exists | `probation_passed`, `connected` |

Recount: 33 unconditional, 14 conditional, 47 maximum keys (was 34); wire size about 1.5 KB; `KvPayload<40>` becomes
`KvPayload<48>` (about 2.3 KB static, shared); transient heap per `device_boot` about 7 to 9 KB for a few milliseconds. Re-run
the `device_boot` size and capacity tests with these numbers. `static`, `ota` and `history` slices stay as pull-on-demand views
for diagnostics and the support report; they are no longer part of the normal OTA path.

### 12.4 Delivery: checked, not guessed (supersedes the settle delay of §5.2)
The event-drop fix (checkpoint 2026-11-28 evening) made `EventDispatcher::emit_event()` return whether a client with an action
subscription received the event, and `ConnectionLatch::flush()` keeps an event pending until it did (retry every
`FLUSH_RETRY_MS` = 500 ms while a client is connected). Consequences for this package:
- `device_boot` is sent through the same checked path: re-arm one `device_boot` latch on every API connect edge (connection
  count rises) and flush it first; when it returns delivered, flush the other latches. No settle timer, no `session_ready_`
  guess. §5.2 keeps the edge detector, drops the delay; the risk "settle delay hides but does not prove the subscription order"
  in §13 is closed by construction.
- `emit_event()` already builds the `HomeassistantActionRequest` itself and sends it per client (no `fire_homeassistant_event`,
  no ESPHome "dropped" warning on a miss). The optional heap saving in §13 (request straight from the payload, no `std::map`)
  is now a local change inside `emit_event()`; take it in step 5 if the heap measurement asks for it.
- Flush order must be chronological. Today it is rollback, sealed, trial_started, safe_recovery, mismatch, firmware_changed,
  recipe_cleared, ota_rejected, so a client that subscribes after the seal gets `flash_stability_sealed` before
  `ota_trial_started`. Required order: `device_boot`, rollback, safe_recovery_entered, trial_started, profile_mismatch,
  ota_rejected, then sealed, then `recipe_changed brand_switch`. Add a test with both latches pending.
- State-change events (`bus_status_changed`, `power_fault_*`, `safe_recovery_cleared`, `slot_swap_*`) are fire-and-forget; a
  miss is healed by the next `device_boot` / telemetry, which is why §12.3 carries the bus verdict (already in §4) and the OTA
  state.

### 12.5 New and changed events
| Event | Policy | Keys | Notes |
| :--- | :--- | :--- | :--- |
| `trial_extended` (new) | immediate, once per trial, sent when `PROBATION_MS` passes without a commit | `slot`, `reason` (`wifi_waiting`), `wifi_gate` (verdict now), `ceiling_s` (300) | after it HA waits for `flash_stability_sealed` or `ota_rollback`; it may poll `ota` at 5 s ONLY in this rare state |
| `ota_failed` (new) | immediate | `stage` (`write`, `verify`, `finish`), `reason` (short code from the ESPHome OTA error), `[progress_pct]` | from the existing OTA listener (`OTA_ERROR`), covers HA, CLI and web OTA; the live event may be lost with the connection, so it is informational |
| `slot_swap_refused` | immediate | `reason` now also `image_verify_failed` (follows `ota_slot_swap_initiated`) | done (checkpoint 2026-11-28 evening) |
| `bus_status_changed` | debounced | as §3.1 | must be ONE event per transition: today `bus_connected` is sent twice per boot (`hvac_online`, then `active`) because two sources feed one debouncer; the new detector has a single source |

Contract: add `values` lists for every enumerated key (`reason`, `kind`, `status`, `stage`, `prev_status`, `flash_status`,
`seal_reason`) to `contract/ha_contract.json`, and make `tests/test_ha_contract.py` fail when a string literal assigned to
one of those keys in the firmware is missing from the list (the `image_verify_failed` addition slipped through with no test on
either side). HA reads the same file. `ota_rejected`, `power_fault_triggered` and `power_fault_cleared` are emitted but not
consumed by the HA integration today; the HA handoff asks for handlers.
Open point: whether the `setup()` inspection (§12.2) lands before WP-ID-1 as a small standalone change (the HA agent can then
drop its `history` re-poll early) or inside WP-ID-1. Decide at the start of the package.

### 12.6 Implementation order additions (extend §9) and tests (extend §10, §11)
- Standalone, before or with step 1 (small, no contract change): chronological flush order (§12.4), one `bus_connected` per
  transition, `setup()` inspection (§12.2), `ota_failed`, contract `values` lists plus the drift test.
  **DONE 2026-11-29 as WP-ID-1a (uncommitted, contract_version stays 1):**
  - [x] chronological flush order (rollback, safe_recovery_entered, firmware_changed, trial_started, profile_mismatch,
    ota_rejected, flash_stability_sealed, recipe_cleared; `device_boot` joins the front in 1b); checked delivery unchanged.
  - [x] one `bus_connected` per transition: single source (the bus state machine), surviving `reason=active`; the debouncer no
    longer marks an undelivered state as emitted (checked delivery, retry at the cooldown, newest state wins).
  - [x] other slot inspected in `setup()` before the banner; `tick_other_slot_inspection` and `OTHER_SLOT_SCAN_DELAY_MS`
    deleted; `[OPENHVAC:SLOTS]` is one settled line at the end of `setup()`; `detect_firmware_change` shares the read.
  - [x] `ota_failed` event + `[OPENHVAC:OTA] state=failed` token (stages: `auth`, `prepare`, `write`, `verify`, `finish`,
    `unknown`; see `ota_failure.h` for what ESPHome's single error byte can tell).
  - [x] contract `values` lists (events and slices) + drift tests in `tests/test_ha_contract.py` (registry of producer
    functions plus a registry-free scan of every literal assigned to an enumerated key). `image_verify_failed` is listed.
  Spec corrections found on the way: the spec's `ota_failed.stage` values `write` / `verify` / `finish` are not all separable
  (ESPHome has one error byte, and `0xFF` also means "client lost"); `auth`, `prepare` and `unknown` were added. The spec's
  "state-change events are fire-and-forget" no longer holds for `bus_*` and `power_fault_*`: the debouncer now retries an
  undelivered state (cheap: no payload is built while no route exists), so Home Assistant learns the current bus state when
  it subscribes.
- With step 5: `device_boot` additions (§12.3) via the checked path, `trial_extended`, `KvPayload<48>`.
  **DONE 2026-11-29 as WP-ID-1b, see §12.7.**
- Tests: flush order with sealed and trial_started both pending; `device_boot` re-armed on every connect edge and retried until
  delivered; `prev_status` never `pending` after setup; banner shows the inspected slot; `trial_extended` fires once at 30 s
  without a commit and never after a commit; `ota_failed` payload; values-list drift test.
- Board acceptance: restart HA in the middle of a trial and confirm HA resyncs from `device_boot` alone with no `ota` poll;
  HA activity shows no `history keys=4` repeats; one `bus_status_changed` per boot; interrupt an OTA and confirm `ota_failed`
  (or, if the connection died, the next `device_boot` is clean).

### 12.7 WP-ID-1b: what was built, and where it differs from the text above (2026-11-29)

Steps 2, 3, 5, 6, 7, 8, 9 and the "with step 5" items of 12.3 to 12.6 are done; steps 1 and 4 (identity strings, `id_block`, the `identity`
subpath) and 10 (generator) are WP-ID-1c. Contract version 2, `HA_CONTRACT_VERSION` 2.

- [x] step 2: `KvPayload<48>` (`modules/events/kv_payload.h`, `EventPayload`), FieldSink convention (`put`, `put_ref`), test-only `KeyRecorder`
  (`tests/cpp/key_recorder.h`); `EventDispatcher::emit()` is on the member payload, `StaticEventPayload`, `to_map()` and the map overloads are deleted.
- [x] step 3: `modules/telemetry/field_groups.h` (`write_recipe_state`, `write_capabilities`, `write_boot_facts`, `write_running_image`,
  `write_firmware_change`, `write_other_slot`, `write_ota_state`, `write_bus_verdict`), used by `static` / `live` / `bus` / `ota` / `history` and
  `device_boot`; the `IdentityTelemetrySlice` alias is deleted (the real slice is 1c).
- [x] step 5: `device_boot` (`write_device_boot` in `modules/telemetry/device_boot.h`, provider `OpenHVACCore::fill_device_boot`), re-armed on
  every API connect edge (client count rises), flushed first through the checked path, the other latches only after it was delivered, no settle
  timer, `boot_id` (`BootId`, RAM only). 26 to 39 keys today; capacity 48 leaves room for the 8 identity keys of 1c (47). `firmware_changed` deleted;
  `trial_extended` (latched, once per trial, dropped by the seal).
- [x] steps 6 to 8: `bus_status_changed`, `recipe_changed` (`service`, `reset`, `brand_switch`), `verbose_debug_changed`, `profile_mismatch.newest_known`.
- [x] step 9: `contract/ha_contract.json` v2, drift tests for every new event and key, the docs of 8.2 (identity docs are 1c).
- Owner additions: the firmware-history stamp is written only after `device_boot` was delivered (`OpenHVACCore::on_device_boot_delivered`); the
  rollback count counts every rollback exactly once (the boot of the old image counts it; RTC `trial_seen` and `rollback_counted`);
  `[OPENHVAC:SWAP] state=refused` fills `from` / `target` / `target_version`; `[OPENHVAC:COMMIT] reason=ota_started` reports the live `wifi_gate`;
  `power_fault_cleared` only after a `power_fault_triggered` of this boot. New token `[OPENHVAC:DEVICE_BOOT]`.

Deviations from the text above:

1. **Bus status source.** The spec's 1 Hz `tick_bus_status` detector was not built; per the owner decision the bus state machine
   (`BusMonitor::set_status_callback`, one call per transition, never in boot grace) stays the single source and 1a's checked debouncer is
   kept. `previous` is the last status that was delivered (it starts at `boot_grace`); there is no silent "priming" sample, `boot_grace -> synced` is
   an ordinary event. `status` is `bus_state_to_key()` only (the `timeout` variant is gone, `reason=timeout` says it).
2. **Test sinks.** `EventSink` / `CheckedEventSink` keep their `std::map` signature as test seams (built only when a sink is installed);
   production never builds a map. The spec's `const KvPayload<48>&` sink would have rewritten about 60 test call sites for no production gain.
3. **`trial_extended` is latched** (once per trial, checked delivery, dropped by the seal), not immediate: its cause is Wi-Fi that is not up, so
   an immediate event would almost never reach HA.
4. **`fill_device_boot` is a sequence of groups in `write_device_boot()`** (a header function the host tests call), the core method only gathers the snapshot.
5. **Heap per `device_boot`.** There is no `std::map` and no per-entry string any more, so the transient is the request's key/value vector (39 entries of two `StringRef`s,
   about 0.6 KB) plus the API's encode buffer (about 1.5 KB frame): estimated 2 to 3 KB for a few milliseconds, not the 7 to 9 KB of the map design.
   The device logs `free` / `min free` before and after each delivery for a bench measurement (acceptance test 3).
6. **Delayed stamp and rollback classification** (not in the spec): rule order is now rollback (an UNREPORTED one) before "same stamp -> none", because a trial
   image that fails before its own `device_boot` was delivered never moves the stamp. See `system_lifecycle_and_ota.md` 3.4, 3.5 and 3.8.1. Documented limit: a power
   cut before a trial image delivered its `device_boot` leaves no trace (`kind=none`).

### 12.8 WP-ID-1c: identity strings and the authenticity stream (2026-11-29)

Steps 1, 4 and 10 are done. Contract version stays 2 (the keys were announced as part of v2).

- [x] step 4: `BoardDescriptor` keeps the raw 96-byte block (`factory_block`, `has_factory_block`, `key_id`), independent of which source won the identity;
  `HardwareIdentity` formats it once in `resolve()` into `id_block_hex_[193]`; `IdentitySnapshot` gains `id_block` (pointer into that buffer) and `key_id`.
  `hw_sku_name(const IdentitySnapshot&)` (`BoardProfile::hw_sku`, `unknown` without a profile) and `identity_source_name(uint8_t)` (`eFuse (locked)`,
  `Factory data`, `Unprovisioned`, `Unknown`) are pure inline functions in `identity_snapshot.h`.
- [x] Field groups `write_identity_names` (5 keys) and `write_authenticity` (`id_source`, `key_id`, conditional `id_block` through `put_ref`) in `field_groups.h`.
  `device_boot` gains the 8 keys: 33 keys minimum, 47 maximum, payload capacity 48 (the `id_block` goes by pointer, never through a 40-byte slot).
- [x] Telemetry subpath `identity` (`IdentityTelemetrySlice`, `BoundedJsonWriter<640>`): the 5 names, `mac`, `id_source`, `key_id`, `[id_block]`.
  Serialised length with a block: **394 bytes** (test asserts it exactly; limit 639); without a block about 190 bytes. `mac` is `system_info::get_mac_address()`, the
  function the events use (test asserts the equality).
- [x] `identity_status` wording: `signed` = the signature field is non-zero, NOT verified; the device does no crypto. Wire values unchanged. Documented in
  `system_evaluator.h`, `ha_interface_reference.md`, `hardware_identity_and_provisioning.md`, `device_authenticity_v2.md`.
- [x] step 10 (reduced, owner decision 2026-11-29): `factory_data_generator.py` writes 64 zero bytes when unsigned and keeps a given 64-byte signature unchanged
  (wrong length raises). No Ed25519 in this repository; signing is the jig's job.
- [x] Contract: `identity` subpath, the 8 keys in `device_boot`, `values` for `identity_status`, `identity_source_name` (producers registered in the drift
  test), `id_source` (telemetry `[1, 2, 3]` as numbers, `device_boot` `["1", "2", "3"]` as strings).

- [x] HA additions (coordinator, same day): (1) service `resend_device_boot` (no variables): `EventDispatcher::request_device_boot()` re-arms `device_boot` (same `boot_id`,
  rebuilt from live state) and flushes it through the checked path; idempotent, stays pending until a client subscribes; chosen over re-sending from `request_telemetry` because
  the device cannot know whether HA's listener existed (delivery to the API client is all it can observe). (2) `recipe_changed` carries `brand` (the RUNNING brand; for
  `brand_switch` the discarded recipe belonged to the previous brand, whose name is `from_brand` of that boot's `device_boot`: the NVS record stores only a brand tag, not the name).
  (3) `contract/ha_contract.json`: `events.wire_encoding` and `events.wire_types` (per event, the keys that are `int` or `bool`; everything else is a string).

Deviations: the two name functions live in `identity_snapshot.h` (included by `hardware_identity.h`) so `device_boot.h` needs no hardware header; the `identity`
`id_source` and the `static` `identity_source` are the same number. `key_id` is `0` when there is no factory block (nothing to verify then; `id_block` is absent).

## 13. Known Decoupling Opportunities & Risks

- `EventDispatcher` still includes `system_info.h` for `mac`; move `mac` into the provider/common writer.
- The provider callback keeps the dispatcher free of module includes, but `OpenHVACCore::fill_device_boot` becomes a long
  function; keep it a sequence of `write_*` calls, no logic.
- `BusMonitor` link events and the 1 Hz detector would otherwise duplicate state tracking; the callback is removed so
  `BusMonitor` only exposes state (this also removes the dispatcher's `bus_monitor.h` include, F-24).
- Optional later saving: build `HomeassistantActionRequest` straight from `KvPayload` (no `std::map`, saves about 4 KB
  transient heap); it touches an ESPHome-internal type, so it stays out of this package unless step 5 measurements demand it.
- Risk: settle delay hides but does not prove the subscription order; the board test watches for the "dropped" warning.
- Risk: `device_boot` per connect on a flapping Wi-Fi link repeats about 1 KB each time; acceptable, HA dedupes.
- Risk: one shared payload member means events must never be emitted from another task or from an ISR.
