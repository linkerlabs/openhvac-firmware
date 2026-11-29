# Module Specification: Events & Status LED

> `EventDispatcher`, `ConnectionLatch`, `EgressDebouncer`, the typed event structs, and `StatusLedManager`.
> Follows [`MODULE_TEMPLATE.md`](MODULE_TEMPLATE.md). Sources of the events:
> [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md), [`power_monitoring.md`](power_monitoring.md),
> [`hvac_bus_monitor_and_recipes.md`](hvac_bus_monitor_and_recipes.md).

---

## 1. Domain Identity & Bounded Context

| Attribute | Specification |
| :--- | :--- |
| **Module Names** | `EventDispatcher`, `ConnectionLatch<T>`, `EgressDebouncer<T>`, `StatusLedManager` |
| **Source Files** | `modules/events/{event_dispatcher,connection_latch,egress_debouncer,openhvac_events}.{h,cpp}`, `modules/hardware/status_led_manager.{h,cpp}` |
| **Domain Scope** | Push notifications to Home Assistant, and the local physical indicator |
| **Mediator Accessors** | `core.events()`, `core.led()` |
| **Primary Consumers** | `OpenHVACCore` (wiring and boot verdicts), YAML services (`dispatch_slot_swap_initiated`), Home Assistant automations |
| **Tests** | `test_event_dispatcher.cpp` (17, covers latch and debouncer), `test_status_led.cpp` (3) |

### 1.1 Architectural Purpose

Two outputs report state to a person:

- **Events** reach Home Assistant as one fire-and-forget event name, `esphome.openhvac_event`, with the specific kind in
  a field. They must survive the gap between "the fault happened" and "Home Assistant is connected", and must not flood
  the API when a signal chatters.
- **The status LED** shows state locally when the network is not helpful. It deliberately stays quiet unless Wi-Fi is up.

### 1.2 Boundary Guardrails

- **Strictly owns**
  - The event vocabulary (`OpenHvacEventType`), payload keys and defaults.
  - The delivery policy: one-shot latching for boot events and leading/trailing debounce for recurring ones.
  - LED priority resolution and blink patterns.
- **Strictly delegated / out of bounds**
  - Deciding *whether* something is a fault: the producers (`PowerMonitor`, `BusMonitor`, `SystemLifecycle`).
  - The API transport: ESPHome (`fire_homeassistant_event`).
  - Owning the GPIO: ESPHome's native `status_led` owns the pin until Wi-Fi is up; `StatusLedManager` takes over
    then and releases it again when Wi-Fi drops.

---

## 2. Architecture & State Model

### 2.1 Component Architecture

```mermaid
classDiagram
    class EventDispatcher {
        -ConnectionLatch rollback_latch_
        -ConnectionLatch stability_latch_
        -ConnectionLatch trial_started_latch_
        -ConnectionLatch safe_recovery_latch_
        -ConnectionLatch mismatch_latch_
        -EgressDebouncer power_fault_debouncer_
        -EgressDebouncer bus_link_debouncer_
        +loop(now)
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
    EventDispatcher *-- ConnectionLatch
    EventDispatcher *-- EgressDebouncer
```

`set_event_sink` and `set_connection_predicate` are dependency-injection seams used by the host tests. In production
neither is set and delivery goes straight to ESPHome's API server.

### 2.2 Event Catalogue (`OpenHvacEventType`)

All events are fired as `esphome.openhvac_event` with `mac` and `event` set, plus the fields below.

| Event | Delivery | Fields | Raised by |
| :--- | :--- | :--- | :--- |
| `ota_rollback` | latched | `reverted_slot`, `reason`, `rollback_count` | Boot verdicts, after a rollback |
| `flash_stability_sealed` | latched | `slot`, `uptime_s`, `reason` (`probation_passed` \| `ota_started` \| `router_absent` \| `credentials_changed` \| `setup_ap_ok`), `[wifi_gate]` | `SystemLifecycle` stability callback (probation pass, Wi-Fi gate at 300 s, or OTA start during the trial) |
| `ota_trial_started` | latched | `slot`, `version`, `probation_s`, `boot_count` | Boot verdicts |
| `safe_recovery_entered` | latched | `slot`, `unstable_boots`, `reset_reason`, `bus_suppressed` | Boot verdicts |
| `profile_mismatch` | latched | `expected`, `detected` | Boot verdicts |
| `safe_recovery_cleared` | immediate | `slot`, `uptime_s` | Recovery cleared callback |
| `ota_slot_swap_initiated` | immediate | `from_slot`, `target_slot`, `target_version` (the OpenHVAC version of the target image, e.g. `0.1.0-alpha.6`; `unknown` when its descriptor cannot be read; not the ESPHome version) | `rollback_boot_slot` service |
| `slot_swap_refused` | immediate | `reason` (`trial_active` \| `inactive_slot_invalid` \| `image_verify_failed`) | `rollback_boot_slot` service (`OpenHVACCore::request_slot_swap`) when the swap is refused, or when it fails after `ota_slot_swap_initiated` was sent (`image_verify_failed`) |
| `ota_rejected` | immediate, and latched after the reboot | `reason` (`no_descriptor`, `invalid_image`), `found_brand`, `running_brand` (informational; a different brand is never a rejection), `after_reboot` (`false` live, `true` for the re-send) | OTA-completed guard in `OtaSlotManager`; the re-send comes from `OpenHVACCore::dispatch_boot_verdicts` |
| `firmware_changed` | latched | `kind` (`first_install`, `update`, `downgrade`, `rebuild`, `brand_switch`, `rollback`, `revert`), `slot`, `from_brand`, `from_version`, `from_commit`, `from_sha` (all four `from_*` absent for `first_install`, `rollback` / `revert` without a readable other slot; `from_sha` is 16 hex chars of the image build SHA); `none` emits nothing | `OpenHVACCore::detect_firmware_change` / `dispatch_boot_verdicts` |
| `recipe_cleared` | latched | `brand` (the running brand), `reason` (`brand_switch`) | `OpenHVACCore::on_image_committed`, at the probation commit, only when a saved recipe of another brand was erased |
| `power_fault_triggered` / `power_fault_cleared` | debounced (2 s) | `dip_mv`, `supply_mv`, `reason` | `PowerMonitor::as_event()` every tick |
| `bus_connected` / `bus_disconnected` | debounced (1 s), checked | `polarity_inverted`, `reason`, `[bus_status]` | `BusMonitor` link callback only: one source, one event per bus state transition. `bus_connected` always has `reason=active`. (Before WP-ID-1a the HVAC-online confirmation also fed the debouncer, so every boot sent `bus_connected` twice: `hvac_online`, then `active`; that reason value no longer exists.) |
| `ota_failed` | immediate, fire-and-forget | `stage` (`auth` \| `prepare` \| `write` \| `verify` \| `finish` \| `unknown`), `reason` (short code, see `ota_failure.h`), `[progress_pct]` (last transfer percentage seen; absent when no data had arrived) | OTA state listener in `OtaSlotManager` on ESPHome `OTA_ERROR` (Home Assistant, CLI and web OTA). The connection usually dies with the transfer, so the live event may be lost; it is informational |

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

- **Flush order is chronological** (WP-ID-1a). `EventDispatcher::on_client_connected()` hands the latched events over in the
  order the story happened, so a client that subscribes late (after the seal) still reads it in order:
  `ota_rollback`, `safe_recovery_entered`, `firmware_changed`, `ota_trial_started`, `profile_mismatch`, `ota_rejected`
  (after reboot), then `flash_stability_sealed`, then `recipe_cleared` (it happens at the commit, after the seal). The old order
  sent `flash_stability_sealed` before `ota_trial_started`. Delivery stays checked: each latch keeps its event until
  `emit_event()` reports a subscribed client received it, the rollback ack runs only after real delivery, and `loop()` retries
  every `FLUSH_RETRY_MS` (500 ms) while a client is connected. Tests: `test_event_dispatcher_flush_order_is_chronological`,
  `test_event_dispatcher_trial_started_precedes_sealed_through_retries`.
- **Latched** events are never dropped for lack of a connection: they are held until the API is ready, delivered once, and then cleared
  (a later occurrence is latched again). A rollback additionally clears the RTC alert
  (via the injected `set_rollback_ack_callback`, wired to `OtaSlotManager::acknowledge_rollback_alert()` in
  `OpenHVACCore::wire_subsystems()`) when delivered.
- **`firmware_changed`** is latched like the others and emitted at most once per boot, after the first Home Assistant API
  connection. Its 8 entries (`mac`, `event`, `kind`, four `from_*`, `slot`) exactly fill the default static payload.
- **`recipe_cleared`** is its own event (4 entries: `mac`, `event`, `brand`, `reason`), sent when the image commit erases a saved recipe
  that belongs to another brand. It can arrive about 30 s after `firmware_changed kind=brand_switch`, never earlier.
- **`ota_rejected` after the reboot.** The live event is usually lost because the device reboots right after a rejection. The
  guard therefore also leaves a note in RTC RAM (`reason`, `found_brand`); the next boot consumes it once and latches the same
  event with `after_reboot: true`. Home Assistant should show one notification per rejection and dedupe the pair.
- **Latched events own their text.** Every latched payload stores its strings in fixed `FixedText<N>` arrays (copied and
  truncated on construction), never `const char *` to a temporary. An earlier `ota_trial_started` pointed at a destroyed
  `std::string` and printed garbage when Home Assistant connected; `test_latched_events_own_their_text_after_the_source_is_gone`
  guards every latched type.
- **Debounced** events fire immediately on the first change, absorb chatter, and finally send the settled state. A
  bounce back to the already-delivered state sends nothing. Delivery is checked here too (WP-ID-1a): `EgressDebouncer`
  only records a state as emitted when `emit_event()` reported delivery. A state nobody received (no subscribed client
  yet) stays pending and is retried one cooldown later; a newer settled state replaces it, so the client that finally
  subscribes gets the CURRENT state, once. Without any route (no sink, no API client) the retry costs one boolean, the
  payload is not built. Side effect, intended: the boot-time `power_fault_cleared` (nominal baseline) is now delivered
  when Home Assistant first subscribes instead of being sent into the void.
- **One `bus_connected` per transition.** The HVAC-online callback only prints the banner; the bus state machine
  (`BusMonitor::set_link_callback`) is the single source of `bus_connected` / `bus_disconnected`. Surviving `reason`:
  `active` (the state-machine reason); `hvac_online` is gone. Test: `test_event_dispatcher_bus_link_same_state_twice_is_one_event`,
  `test_event_dispatcher_bus_link_undelivered_state_is_retried_not_marked_emitted`.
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
| override | factory jig / diagnostics set it | any | as set |
| 0 | Wi-Fi not connected | `OFF` | Pin released to ESPHome `status_led` |
| 1 | hardware fault (power fault or profile mismatch) | `HARDWARE_FAULT` | 100 ms on, 900 ms off (1 s) |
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
    EV->>LC: rollback_ack_callback() -> acknowledge_rollback_alert()
```

**Console twin of the events.** Each lifecycle event is also written as a one-line `[OPENHVAC:*]` token on the UART console and the live TCP stream (`CHANGE`, `TRIAL`, `COMMIT`, `ROLLBACK`, `SWAP`, `OTA`, `RECOVERY`; plus `SLOTS`, which has no event twin and reports the other OTA slot; see `telemetry_and_diagnostics.md` section 3.5), at the moment the fact happens, independent of whether Home Assistant is connected. Comparing the token with the event shows delivery delay and loss.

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

`emit()` builds a bounded `StaticEventPayload<8>` on the stack (`mac`, `event`, then the typed fields), converts it with
`to_map()` and sends it with `emit_event()`. Names without a `.` get the `esphome.` prefix.

### 3.3 LED Ownership

`tick()` resolves the mode and writes the pin only when the level changes. When the mode is `OFF` it forgets its last
written level so ESPHome's native `status_led` can drive the pin; that is why a hardware fault is **not visible on the LED
while Wi-Fi is down** (by design: the native LED already shows the connection problem).

---

## 4. Hardware & Memory Constraints

| Constraint | Budget / Value | Rationale |
| :--- | :--- | :--- |
| **Execution context** | Main loop | `loop()` is a few comparisons; emission only on state change |
| **Pin** | `GPIO2` (strapping pin) | Output only after boot; `ignore_strapping_warning: true` in the board YAML |
| **Heap** | `to_map()` allocates a `std::map` per emitted event | Rare by construction (latched or debounced), see §6 |
| **Stack** | `StaticEventPayload<8>` | Fixed capacity, no heap while building |
| **NVS / flash** | None | Latches are RAM only; the rollback alert is cleared in RTC |
| **RTC** | Reads/clears `pending_alert` through `OtaSlotManager` | |
| **Interrupt context** | Unsafe | |

---

## 5. Public API Specification & Usage

```cpp
// Boot-time, from OpenHVACCore::dispatch_boot_verdicts()
void EventDispatcher::dispatch_trial_started(const OtaTrialStartedEvent &e);
void EventDispatcher::dispatch_rollback(const OtaRollbackEvent &e);
void EventDispatcher::dispatch_profile_mismatch(const ProfileMismatchEvent &e);

// Recurring, rate-limited
void EventDispatcher::dispatch_power_fault(const PowerFaultEvent &e, uint32_t now = 0);
void EventDispatcher::dispatch_bus_link(const BusLinkEvent &e, uint32_t now = 0);

// Tuning
void EventDispatcher::set_power_fault_cooldown(uint32_t ms);   // default timeouts::POWER_FAULT_DEBOUNCE_MS = 2000
void EventDispatcher::set_bus_link_cooldown(uint32_t ms);      // default timeouts::BUS_LINK_DEBOUNCE_MS = 1000

// Status LED
void StatusLedManager::set_mode_override(StatusLedMode mode);  // factory jig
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

- **Heap in the event path.** `StaticEventPayload` removed the map from construction, but `to_map()` still builds a
  `std::map<std::string, std::string>` per emit, and `emit_event` takes one. Passing the bounded payload to the API call
  directly would make the path allocation-free.
- **Duplicate payload overloads.** `populate_event_payload` exists for both `StaticEventPayload` and
  `std::map` for every event type. Once the map path is gone, delete the map overloads so there is one definition per event.
- **`POLARITY_INVERTED` event is never emitted.** The enum value and string exist, but polarity is carried inside
  `bus_connected`/`bus_disconnected` (`polarity_inverted` field). Remove the enum value or emit it.
- **Debounce asymmetry.** Each recurring topic keeps a single `emitted_state_`; if power and bus both flap, they are
  independent (intended), but there is no global rate limit on total events per second.
- **LED silent without Wi-Fi.** A bench technician without Wi-Fi sees no hardware-fault pattern. If that matters for
  the factory flow, use `set_mode_override` from the jig path (already supported) or add a boot-time exemption.
- **Boot alerts depend on an action-subscribed client.** Latched events are held until a client with a service-call
  subscription exists (see 3.1). A client that never subscribes (for example a bare ESPHome dashboard log connection) does not
  consume them. Latches are RAM only: a reboot before delivery loses all of them except the `ota_rollback` RTC alert.
