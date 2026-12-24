# Module Specification: Events & Status LED

> `EventDispatcher`, `ConnectionLatch`, `EgressDebouncer`, `KvPayload`, the typed event structs, and `StatusLedManager`.
> Event contract version 3 (`contract/ha_contract.json`).
>  Sources of the events:
> [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md), [`power_monitoring.md`](power_monitoring.md),
> [`hvac_bus_monitor_and_recipes.md`](hvac_bus_monitor_and_recipes.md).

---

## 1. Domain Identity & Bounded Context

| Attribute | Specification |
| :--- | :--- |
| **Module Names** | `EventDispatcher`, `ConnectionLatch<T>`, `EgressDebouncer<T>`, `StatusLedManager` |
| **Source Files** | `modules/events/{event_dispatcher,connection_latch,egress_debouncer,openhvac_events,kv_payload}.{h,cpp}`, `modules/telemetry/{field_groups,device_boot}.h`, `modules/hardware/status_led_manager.{h,cpp}` |
| **Domain Scope** | Push notifications to Home Assistant, and the local physical indicator |
| **Mediator Accessors** | `core.events()`, `core.led()` |
| **Primary Consumers** | `OpenHVACCore` (wiring and boot verdicts), YAML services (`dispatch_slot_swap_initiated`), Home Assistant automations |
| **Tests** | `test_event_dispatcher.cpp` (latch and debouncer), `test_wp_id1b.cpp` (KvPayload, field groups, `device_boot`, stamp-after-delivery, rollback count), `test_status_led.cpp` (9) |

### 1.1 Architectural Purpose

Two outputs report state to a person:

- **Events** reach Home Assistant as one fire-and-forget event name, `esphome.openhvac_event`, with the specific kind in
  a field. They must survive the gap between "the fault happened" and "Home Assistant is connected", and must not flood
  the API when a signal chatters.
- **The status LED** shows state locally when the network is not helpful: a slow flash while the unit waits for Wi-Fi,
  and the health and fault patterns once it is connected.

### 1.2 Boundary Guardrails

- **Strictly owns**
  - The event vocabulary (`OpenHvacEventType`), payload keys and defaults.
  - The delivery policy: one-shot latching for boot events and leading/trailing debounce for recurring ones.
  - LED priority resolution and blink patterns.
- **Strictly delegated / out of bounds**
  - Deciding *whether* something is a fault: the producers (`PowerMonitor`, `BusMonitor`, `SystemLifecycle`).
  - The API transport: ESPHome (`fire_homeassistant_event`).
  - Driving errors and warnings while connected: ESPHome's native `status_led` shares the pin (see 3.3).
  - Choosing the pin: the board table ([identity](hardware_identity_and_provisioning.md)). Both get the same pin.

---

## 2. Architecture & State Model

### 2.1 Component Architecture

```mermaid
classDiagram
    class EventDispatcher {
        -KvPayload~48~ payload_
        -bool device_boot_pending_
        -ConnectionLatch rollback_latch_
        -ConnectionLatch stability_latch_
        -ConnectionLatch trial_started_latch_
        -ConnectionLatch trial_extended_latch_
        -ConnectionLatch safe_recovery_latch_
        -ConnectionLatch safe_recovery_cleared_latch_
        -ConnectionLatch mismatch_latch_
        -ConnectionLatch ota_rejected_latch_
        -ConnectionLatch recipe_changed_latch_
        -EgressDebouncer power_fault_debouncer_
        -EgressDebouncer bus_status_debouncer_
        +loop(now)
        +set_device_boot_provider(fn)
        +dispatch_*(event)
        +on_client_connected()
        +set_event_sink(fn)
        +set_connection_predicate(fn)
    }
    class ConnectionLatch~T~ {
        +set(event)
        +flush(emit_fn) bool
    }
    class EgressDebouncer~T~ {
        +update(state, now, emit_fn) bool
        +loop(now, emit_fn) bool
    }
    class StatusLedManager {
        +setup(pin, inverted)
        +resolve_active_mode() StatusLedMode
        +evaluate_pattern(mode, now)$ bool
        +tick(now)
    }
    class LedPinClaim {
        +hold(now)
        +release()
        +is_held(now) bool
    }
    StatusLedManager ..> LedPinClaim
    class KvPayload~N~ {
        +put(key, value)
        +put_ref(key, long_value)
        +clear()
        +overflow() bool
    }
    EventDispatcher *-- ConnectionLatch
    EventDispatcher *-- EgressDebouncer
    EventDispatcher *-- KvPayload
```

All event payloads are built in the ONE `KvPayload<48>` member (`EventPayload`): keys are string literals (never copied),
values up to 39 characters are copied, a longer one goes through `put_ref()`. The field writers in
`modules/telemetry/field_groups.h` (`write_recipe_state`, `write_capabilities`, `write_boot_facts`, `write_running_image`,
`write_firmware_change`, `write_other_slot`, `write_ota_state`, `write_bus_verdict`) are templates on the sink and are shared with the
telemetry slices, so an event key and its telemetry twin cannot drift. `tests/test_ha_contract.py` reads the writers.

`set_event_sink`, `set_checked_event_sink` and `set_connection_predicate` are dependency-injection seams used by the host
tests (the sinks receive a `std::map` built from the payload only when installed). In production none is set and
`emit_event()` builds ESPHome's `HomeassistantActionRequest` straight from the payload, no `std::map`.

### 2.2 Event Catalogue (`OpenHvacEventType`)

All events are fired as `esphome.openhvac_event` with `mac` and `event` set, plus the fields below.

| Event | Delivery | Fields | Raised by |
| :--- | :--- | :--- | :--- |
| `device_boot` | per connect: re-armed on EVERY API client connect edge, flushed first | see [`ha_interface_reference.md`](ha_interface_reference.md) §3 (running image, `kind` + `from_*`, other slot, recipe, bus verdict, OTA state, `boot_id`) | `BootReporter::fill_device_boot` through `write_device_boot()` (`modules/telemetry/device_boot.h`) |
| `ota_rollback` | latched | `failed_slot`, `failed_ver`, `reverted_slot`, `reason`, `rollback_count` | Boot verdicts, after a rollback |
| `flash_stability_sealed` | latched | `slot`, `uptime_s`, `reason` (`probation_passed` \| `ota_started` \| `router_absent` \| `credentials_changed` \| `setup_ap_ok`), `[wifi_gate]` (live verdict) | `SystemLifecycle` stability callback (probation pass, Wi-Fi gate at 300 s, or OTA start during the trial) |
| `ota_trial_started` | latched | `slot`, `version`, `probation_s`, `boot_count` | Boot verdicts |
| `trial_extended` | latched, once per trial, dropped by the seal | `slot`, `reason` (`wifi_waiting`), `wifi_gate`, `ceiling_s` (300) | `SystemLifecycle::poll_runtime` when `PROBATION_MS` passed without a commit |
| `safe_recovery_entered` | latched | `slot`, `unstable_boots`, `reset_reason`, `bus_suppressed`, `hvac_disabled` | Boot verdicts |
| `profile_mismatch` | latched | `newest_known`, `detected` | Boot verdicts |
| `safe_recovery_cleared` | **legacy, never sent**; latched, never before a pending `safe_recovery_entered` | `slot`, `uptime_s` | Recovery cleared callback |
| `ota_slot_swap_initiated` | immediate | `from_slot`, `target_slot`, `target_version` (the OpenHVAC version of the target image, e.g. `0.1.0-alpha.6`; `unknown` when its descriptor cannot be read; not the ESPHome version) | `rollback_boot_slot` service |
| `slot_swap_refused` | immediate | `reason` (`trial_active` \| `inactive_slot_invalid` \| `image_verify_failed`) | `rollback_boot_slot` service (`OpenHVACCore::request_slot_swap`) when the swap is refused, or when it fails after `ota_slot_swap_initiated` was sent (`image_verify_failed`) |
| `ota_rejected` | immediate, and latched after the reboot | `reason` (`no_descriptor`, `invalid_image`, `wrong_model`), `found_brand`, `running_brand` (informational; a different brand is never a rejection), `after_reboot` (`false` live, `true` for the re-send) | OTA-completed guard in `OtaSlotManager`; the re-send comes from `BootReporter::dispatch_boot_verdicts` |
| `recipe_changed` | `service` / `reset`: immediate; `brand_switch`: latched | `source`, `brand` (the running brand), `recipe`, `recipe_src`, `recipe_ovr`, `uart_cfg`, `baud` (effective state after the change), `persisted` | `BusMonitor::apply_recipe` / `reset_config` through `set_recipe_changed_callback`; `BootReporter::on_image_committed` for `brand_switch` (a saved recipe of another brand was erased at the probation commit) |
| `power_fault_triggered` / `power_fault_cleared` | debounced (2 s), checked | `dip_mv`, `supply_mv`, `[reason]` | `PowerMonitor::as_event()` every tick; `power_fault_cleared` only after a `power_fault_triggered` was sent in this boot |
| `bus_status_changed` | debounced (1 s), checked | `status`, `previous` (last status that reached HA), `hvac_online`, `latency_ms`, `[reason]` | `BusMonitor` status callback only: one source, one event per verdict / AC link change; latency alone never emits |
| `verbose_debug_changed` | immediate | `enabled` | `TelemetryStreamer::set_verbose_debug` (real changes only) |
| `setup_state_changed` | immediate, checked delivery (an acknowledgement; `device_boot.setup_state` is the truth) | `state` (`virgin` / `configured`), `source` (`complete` / `reset_setup` / `reset_full`), `changed`, `persisted` | `OpenHVACCore::complete_setup` / `request_factory_reset` ([`setup_state.md`](setup_state.md)) |
| `ota_failed` | immediate, fire-and-forget | `stage` (`auth` \| `prepare` \| `write` \| `verify` \| `finish` \| `unknown`), `reason` (short code, see `ota_failure.h`), `[progress_pct]` (last transfer percentage seen; absent when no data had arrived) | OTA state listener in `OtaSlotManager` on ESPHome `OTA_ERROR` (Home Assistant, CLI and web OTA). The connection usually dies with the transfer, so the live event may be lost; it is informational |

**Removed in contract v2 (no aliases):** `firmware_changed` (now `device_boot.kind`), `bus_connected` / `bus_disconnected` (now `bus_status_changed`),
`recipe_cleared` (now `recipe_changed source=brand_switch`); `profile_mismatch.expected` is `newest_known`.

### 2.3 Delivery Policies

```mermaid
flowchart TD
    subgraph Latched["Boot / lifecycle events"]
        L1[dispatch_x] --> L2[latch.set]
        L2 --> L3{API connected with state subscription?}
        L3 -- yes --> L4[flush: emit once, clear]
        L3 -- no --> L5[stay pending]
        L5 --> L6[loop: retry when connected]
    end
    subgraph Debounced["Recurring telemetry"]
        D1[update candidate] --> D2{same as last emitted?}
        D2 -- yes --> D3[cancel pending]
        D2 -- no --> D4{cooldown expired?}
        D4 -- yes --> D5[emit now: leading edge]
        D4 -- no --> D6[hold as trailing candidate]
        D6 --> D7[loop: emit settled state when cooldown ends]
    end
```

- **`device_boot` first, flush order chronological**. On every false-to-true change of the API client count (`loop()`
  and every `dispatch_*` that finds a connection) `device_boot` is re-armed; `flush_pending()` sends it FIRST through the same
  checked path (`emit_event()` true = a client with an action subscription received it) and only when it was delivered flushes the
  latches, in the order the story happened: `ota_rollback`, `safe_recovery_entered`, `ota_trial_started`, `profile_mismatch`,
  `ota_rejected` (after reboot), `safe_recovery_cleared`, `trial_extended`, then `flash_stability_sealed`, then `recipe_changed`
  (`brand_switch`; it happens at the commit, after the seal). This is the order of one flush pass, not a strict queue: only an
  undelivered `device_boot` holds everything back. A latch whose send fails stays pending while the later ones are still tried,
  so it can arrive after them on the next retry. The one enforced pair is `safe_recovery_cleared`, which is not sent while
  `safe_recovery_entered` is pending. There is no settle timer: delivery is confirmed, not guessed, and the delivered callback
  (`set_device_boot_delivered_callback`) is where the core stamps the firmware history (see
  [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md) section 3.5). `loop()` retries every `FLUSH_RETRY_MS` (500 ms) while a client is
  connected. Tests: `test_event_dispatcher_flush_order_is_chronological`, `test_event_dispatcher_trial_started_precedes_sealed_through_retries`,
  `device_boot_is_sent_first_on_every_connect_edge_and_is_acknowledged_each_time`, `device_boot_is_retried_until_delivered_and_holds_back_the_latches`.
- **Latched** events are never dropped for lack of a connection: they are held until the API is ready, delivered once, and then cleared
  (a later occurrence is latched again). A rollback additionally clears the RTC alert
  (via the injected `set_rollback_ack_callback`, wired to `RtcStateStore::acknowledge_alert()` in
  `OpenHVACCore::wire_subsystems()`) when delivered. A pending latch lives in RAM only and is lost on a reboot.
- **`safe_recovery_cleared` is legacy and never sent:** Safe Recovery does not end by itself (a restart, a power cycle or a new
  image ends it). The type and its latch remain until Home Assistant drops them.
- **`device_boot`** carries the change of this boot (`kind`, always present, `none` when nothing changed) and is sent on every connect with
  the same `boot_id` for the whole boot; Home Assistant dedupes the one-shot work on (`mac`, `boot_id`). It replaces `firmware_changed`.
- **`recipe_changed`** `service` / `reset` are immediate (they follow a call the user is waiting for); `brand_switch` is latched like the other
  boot events (it can arrive about 30 s after `device_boot kind=brand_switch`, never earlier) and is informational: the erased record was never applied.
- **`trial_extended`** is latched (once per trial), because its cause (Wi-Fi not up) usually means HA is not connected at that moment; it is
  dropped by `dispatch_stability_sealed`, so it is never delivered after a commit.
- **`ota_rejected` after the reboot.** The live event is usually lost because the device reboots right after a rejection. The
  guard therefore also leaves a note in RTC RAM (`reason`, `found_brand`); the next boot consumes it once and latches the same
  event with `after_reboot: true`. Home Assistant should show one notification per rejection and dedupe the pair.
- **Latched events own their text.** Every latched payload stores its strings in fixed `FixedText<N>` arrays (copied and
  truncated on construction), never `const char *` to a temporary. An earlier `ota_trial_started` pointed at a destroyed
  `std::string` and printed garbage when Home Assistant connected; `test_latched_events_own_their_text_after_the_source_is_gone`
  guards every latched type.
- **Debounced** events fire immediately on the first change, absorb chatter, and finally send the settled state. A
  bounce back to the already-delivered state sends nothing. Delivery is checked here too: `EgressDebouncer`
  only records a state as emitted when `emit_event()` reported delivery. A state nobody received (no subscribed client
  yet) stays pending and is retried one cooldown later; a newer settled state replaces it, so the client that finally
  subscribes gets the CURRENT state, once. Without any route (no sink, no API client) the retry costs one boolean, the
  payload is not built. The boot-time `power_fault_cleared` (nominal baseline sample) is NOT news and is never sent:
  `power_fault_cleared` goes out only after a `power_fault_triggered` was delivered in this boot (a fault Home Assistant never heard of
  is not "cleared" either).
- **One `bus_status_changed` per transition.** The HVAC-online callback only prints the banner; the bus state machine
  (`BusMonitor::set_status_callback`) is the single source. `operator==` of `BusStatusEvent` compares `status` and `hvac_online` only, so
  a latency change alone never emits; `previous` is the last status that was DELIVERED (it starts at `boot_grace` and moves only on
  delivery). `reason` is conditional. Tests: `test_event_dispatcher_bus_status_same_state_twice_is_one_event`,
  `test_event_dispatcher_bus_status_undelivered_state_is_retried_not_marked_emitted`,
  `test_event_dispatcher_bus_status_edge_trigger_and_previous`.
- **`ota_failed`** is immediate and not latched. Stage and reason come from the one error byte ESPHome's `OTA_ERROR`
  notification carries (an `OTAResponseTypes` value; the progress argument is 0.0 at an error, so the listener remembers the
  last `OTA_IN_PROGRESS` percentage). There is no separate write/verify notification: `write` is the flash-write error,
  `verify` the MD5 / signature / downgrade / table checks inside `end()`, `finish` the `end()` / set-boot-partition failures,
  `prepare` everything before the first byte, `auth` a wrong password. `0xFF` (`unknown`) is also what ESPHome reports when
  the CLIENT stops sending (timeout, connection lost mid-transfer) and for every web_server upload failure, so those cannot be
  told apart. Mapping: `modules/lifecycle/ota_failure.h` (host-tested). The same fact is written as `[OPENHVAC:OTA] state=failed`.
- **Enumerated values** of `reason`, `kind`, `stage`, `bus_status`, `reset_reason`, slots and so on are listed in
  `contract/ha_contract.json` under `values` (per event and per telemetry slice); `tests/test_ha_contract.py` fails when the
  firmware can produce a literal that a list lacks.

### 2.4 LED Priority (`StatusLedMode`)

First match wins:

| Priority | Condition | Mode | Pattern (per period) |
| :---: | :--- | :--- | :--- |
| override | factory tooling / diagnostics set it | any | as set |
| 0a | Wi-Fi not connected, and the no-radio calibration window or an ESPHome error (`STATUS_LED_ERROR`, for example Safe Recovery) | `OFF` | Pin left to the calibration result, or to ESPHome's fast error blink |
| 0b | Wi-Fi not connected: scanning, associating, reconnecting, setup hotspot | `WIFI_WAIT` | 500 ms on, 500 ms off (1 s) |
| 1 | hardware fault (power fault) | `HARDWARE_FAULT` | 100 ms on, 900 ms off (1 s) |
| 2 | bus fault | `BUS_FAULT` | triple 50 ms blip (1 s) |
| 3 | OTA trial in progress | `OTA_TRIAL` | double 100 ms pulse (1 s) |
| 4 | otherwise | `HEALTHY` | 40 ms strobe every 3 s; a received HVAC frame adds a 20 ms wink |

`SOLID_ON` exists for calibration and override use. `evaluate_pattern(mode, now_ms)` is a pure function of time.

---

## 3. Component Interaction & Mechanics

### 3.1 Sequence: a rollback reaches Home Assistant

```mermaid
sequenceDiagram
    autonumber
    participant Core as OpenHVACCore
    participant LC as SystemLifecycle
    participant EV as EventDispatcher
    participant API as ESPHome API
    participant HA as Home Assistant

    Core->>LC: boot: is_ota_rolled_back()
    Core->>EV: dispatch_rollback(evt)
    EV->>EV: rollback_latch_.set(evt)
    Note over EV,API: Wi-Fi/API not up yet, event stays latched
    loop each tick (retry spacing 500 ms)
        Core->>EV: loop(now)
        EV->>API: is_connected() then per client send_homeassistant_action()
        API-->>EV: false (client has no service_call_subscription yet)
    end
    API-->>EV: true (a client had subscribed)
    EV->>HA: fire esphome.openhvac_event {event: ota_rollback, ...}
    EV->>LC: rollback_ack_callback() -> RtcStateStore::acknowledge_alert()
```

**Console twin of the events.** Each lifecycle event is also written as a one-line `[OPENHVAC:*]` token on the UART console and the live TCP stream (`CHANGE` = the `kind` / `from_*` of `device_boot`, `DEVICE_BOOT` = it was delivered, `TRIAL`, `COMMIT`, `ROLLBACK`, `SWAP`, `OTA`, `RECOVERY`; plus `SLOTS`, which has no event twin and reports the other OTA slot; see `telemetry_and_diagnostics.md` section 3.5), at the moment the fact happens, independent of whether Home Assistant is connected. Comparing the token with the event shows delivery delay and loss.

**Delivery contract (closes the event-drop race).** ESPHome sends an event only to clients that subscribed to HA actions
(`service_call_subscription`, set by `SubscribeHomeAssistantServicesRequest`), a different and private flag from the state
subscription, and a client usually connects well before it subscribes. The dispatcher therefore no longer guesses from
`is_connected_with_state_subscription()`. `emit_event()` builds the same `HomeassistantActionRequest` ESPHome's
`fire_homeassistant_event()` does and calls `APIConnection::send_homeassistant_action()` on each active client, which returns
`false` without a subscription. A latched event stays pending (and the rollback ack does not run) until that returns `true`;
`loop()` retries every `FLUSH_RETRY_MS` (500 ms) while a client is connected. Delivery means "queued to a subscribed client's
socket", not "processed by Home Assistant". Immediate (non-latched) events such as `slot_swap_refused` use the same path and
are dropped silently when nobody is subscribed.

### 3.2 Payload Construction

`emit()` clears the shared `KvPayload<48>` member, puts `mac` and `event`, lets the event's `populate_event_payload` overload put its keys and
hands the payload to `emit_event()`, which builds the API request from it (strings are views into the payload and into literals). `device_boot`
is built the same way by the provider (`BootReporter::fill_device_boot`): one `PlatformSnapshot` (asserted < 512 B) and a `SystemVerdict` on
the stack, then a sequence of `write_*` groups; the payload itself never lives on the stack. Entry 49 or a value over 39 characters sets
`overflow()` and logs one warning per boot; the tests assert no current event overflows (`device_boot` is the largest).

### 3.3 LED Ownership

Two writers share the pin: `StatusLedManager` and ESPHome's native `status_led` (errors and warnings, also while a
blocking OTA upload runs). `tick()` resolves the mode and writes the pin only when the level changes, except in
`WIFI_WAIT`, where it writes on every tick. When the mode is `OFF` it forgets its last written level so `status_led` can
drive the pin.

In `WIFI_WAIT` the manager also holds `LedPinClaim` (`device_led_claim()`), and `BoardLedPin::digital_write` drops
ESPHome's writes while it is held, so the two patterns do not mix. In every other mode ESPHome's writes pass, so the
warning blink of an OTA upload over Wi-Fi is unchanged. The claim is a lease of `PIN_CLAIM_LEASE_MS` (500 ms) renewed by
each tick:

- it is released at once when `WIFI_WAIT` ends (connected, ESPHome error, override); on a change to `OFF` the LED is
  switched off first, so it does not stay lit;
- a loop that stops ticking loses it. An ESPHome OTA upload over the setup hotspot blocks the main loop, so its warning
  blink takes the pin after at most 500 ms;
- an upload through the hotspot's web page runs in the HTTP server task, the loop keeps ticking and the LED keeps the
  `WIFI_WAIT` flash.

A hardware or bus fault is **not visible on the LED while Wi-Fi is down**: the waiting flash takes priority.

**Which pin.** The board YAML gives ESPHome's `status_led` the pin `openhvac_board_led`, an adapter (`BoardLedPin`,
`modules/hardware/board_led_pin.h`) that reads the identity and drives the `led_pin` of the board. ESPHome's blink patterns
for errors and warnings are unchanged. A board that is not listed, or a unit without a valid label, has no LED pin: ESPHome,
`StatusLedManager`, the BOOT window, self-calibration and the unprovisioned halt then drive nothing.

---

## 4. Hardware & Memory Constraints

| Constraint | Budget / Value | Rationale |
| :--- | :--- | :--- |
| **Execution context** | Main loop | `loop()` is a few comparisons; emission only on state change |
| **Pin** | From the board table: `GPIO2` on Rev 1.0 (strapping pin), `GPIO13` on Rev 1.1 | Configured only after the board is identified; the YAML names no GPIO |
| **Heap** | none in the domain; `emit_event()` allocates the request's key/value vector (about 16 B per entry, 0.6 KB for a full `device_boot`) | transient, freed on return; no `std::map` any more |
| **Stack** | none for the payload (`KvPayload<48>` member, 2.7 KB static, shared by all events); `fill_device_boot` holds one `PlatformSnapshot` (< 512 B) and a `SystemVerdict` (about 60 B) | Main loop only, one event at a time |
| **NVS / flash** | One NVS `u64` write per DELIVERED firmware change (the history stamp, after `device_boot`); none per connect | Latches are RAM only; the rollback alert is cleared in RTC |
| **RTC** | Reads/clears `pending_alert` through `OtaSlotManager` | |
| **Interrupt context** | Unsafe | |

---

## 5. Public API Specification & Usage

```cpp
// Boot-time, from BootReporter::dispatch_boot_verdicts()
void EventDispatcher::dispatch_trial_started(const OtaTrialStartedEvent &e);
void EventDispatcher::dispatch_rollback(const OtaRollbackEvent &e);
void EventDispatcher::dispatch_profile_mismatch(const ProfileMismatchEvent &e);

// Recurring, rate-limited
void EventDispatcher::dispatch_power_fault(const PowerFaultEvent &e, uint32_t now = 0);
void EventDispatcher::dispatch_bus_status(const BusStatusEvent &e, uint32_t now = 0);
void EventDispatcher::dispatch_recipe_changed(const RecipeChangedEvent &e);
void EventDispatcher::dispatch_verbose_debug_changed(const VerboseDebugChangedEvent &e);
void EventDispatcher::dispatch_setup_state_changed(const SetupStateChangedEvent &e);
void EventDispatcher::set_device_boot_provider(DeviceBootProvider p);  // void(EventPayload &)

// Tuning
void EventDispatcher::set_power_fault_cooldown(uint32_t ms);   // default timeouts::POWER_FAULT_DEBOUNCE_MS = 2000
void EventDispatcher::set_bus_status_cooldown(uint32_t ms);    // default timeouts::BUS_STATUS_DEBOUNCE_MS = 1000

// Status LED
void StatusLedManager::set_mode_override(StatusLedMode mode);  // factory tooling
void StatusLedManager::clear_mode_override();
```

Home Assistant automation trigger:

```yaml
trigger:
  - platform: event
    event_type: esphome.openhvac_event
    event_data:
      event: ota_rollback
```

---

## 6. Known Decoupling Opportunities & Future Improvements

- **Heap in the event path.** Gone: no `std::map`, no per-entry strings. The remaining transient allocation is the request's key/value
  vector inside `emit_event()` (about 0.6 KB for the largest event).
- **`POLARITY_INVERTED` event is never emitted.** Polarity is the `polarity_inverted` value of `bus_status`; there is no such event type any more.
- **Debounce asymmetry.** Each recurring topic keeps a single `emitted_state_`; if power and bus both flap, they are
  independent (intended), but there is no global rate limit on total events per second.
- **No fault pattern without Wi-Fi.** A bench technician without Wi-Fi sees the waiting flash, not the hardware-fault pattern. If that matters for
  the factory flow, use `set_mode_override` from the factory path (already supported) or add a boot-time exemption.
- **Boot alerts depend on an action-subscribed client.** Latched events are held until a client with a service-call
  subscription exists (see 3.1). A client that never subscribes (for example a bare ESPHome dashboard log connection) does not
  consume them. Latches are RAM only: a reboot before delivery loses all of them except the `ota_rollback` RTC alert, and every
  fact that matters is re-sent by the next `device_boot` (`kind`, other slot, OTA state, bus verdict); the firmware-history stamp is
  written only after `device_boot` was delivered, so an undelivered change is reported again on the next boot.
