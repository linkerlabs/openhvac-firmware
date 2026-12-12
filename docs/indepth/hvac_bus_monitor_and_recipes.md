# Module Specification: HVAC Bus Monitor & Protocol Recipes

> **In-depth guide to the physical HVAC bus**: `BusMonitor`, `HvacConfigManager` (`HvacProtocolConfig`,
> `HvacRecipeRecord`) and `UartSandbox`.
> Follows [`MODULE_TEMPLATE.md`](MODULE_TEMPLATE.md). Frame observability is documented in
> [`telemetry_and_diagnostics.md`](telemetry_and_diagnostics.md); protection of the UART from third-party drivers in
> [`uart_sandbox.md`](uart_sandbox.md).
>
> *This file was previously `hvac_bus_and_telemetry.md`. The observability half moved to its own document.*

---

## 1. Domain Identity & Bounded Context

| Attribute | Specification |
| :--- | :--- |
| **Module Names** | `BusMonitor`, `HvacConfigManager`, `UartSandbox` |
| **Source Directory** | `components/openhvac_core/modules/hvac/` |
| **Domain Scope** | Physical communication bus to the indoor unit |
| **Mediator Accessor** | `core.bus()` |
| **Primary Consumers** | `OpenHVACCore` (loop, wiring), `SystemEvaluator` (verdicts), `TelemetryDispatcher` (`bus` slice), YAML services |

### 1.1 Architectural Purpose

OpenHVAC sits between the ESPHome climate driver and the air conditioner. The driver speaks the brand protocol;
this domain makes the *wire* trustworthy:

1. Observe the UART without letting the IDF driver swallow hardware error flags.
2. Turn raw activity and error counters into one debounced **bus verdict** (`BusState`).
3. Apply the electrical profile the connected unit needs as a **layered recipe** (compiled brand profile as the
   immutable base, plus a small persisted override), and keep third-party drivers from silently undoing it.

### 1.2 Boundary Guardrails

- **Strictly owns**
  - UART error counters and the raw interrupt-flag inspection (`UART_LL_GET_HW`).
  - The bus state machine and its debounce.
  - The compiled UART base (from the brand YAML) and the 32-byte override record in NVS namespace `hvac_cfg`, key `recipe`.
  - The UART call guards and the inversion mask that survives driver re-initialization (`UartSandbox`).
- **Strictly delegated / out of bounds**
  - HVAC protocol framing and climate control: the brand driver (e.g. CN105 library).
  - Console and TCP output of frames: `TelemetryStreamer` (this domain only emits `BusFrameEvent`s).
  - Selecting *which* recipe a unit needs: Home Assistant / the user. The firmware never guesses a polarity.
  - Event rate limiting: `EventDispatcher`.

---

## 2. Architecture & State Model

### 2.1 Component Architecture

```mermaid
classDiagram
    class BusMonitor {
        -BusState state_
        -BusActivityStats stats_
        -UartErrorCounters errors_
        -HvacProtocolConfig base_
        -HvacRecipeOverride active_
        -HvacProtocolConfig effective_
        +loop(boot_time_ms)
        +snoop_rx(data, len)
        +snoop_tx(data, len)
        +apply_recipe(...) bool
        +reset_config()
        +get_link_event() BusLinkEvent
    }
    class HvacConfigManager {
        <<static>>
        +nvs_store() HvacRecipeStore
        +apply_uart_hardware(port, cfg) bool
    }
    class UartSandbox {
        <<static, linker wrappers>>
        +set_active_inversion_mask(mask)
        +get_active_inversion_mask() uint32_t
        +resolve_target_uart_for_*() int
    }
    class EventDispatcher
    class TelemetryStreamer
    BusMonitor --> HvacConfigManager : load / apply recipe
    HvacConfigManager --> UartSandbox : publishes inversion mask
    BusMonitor ..> EventDispatcher : link / online callbacks
    BusMonitor ..> TelemetryStreamer : frame callback
```

### 2.2 Bus State Machine (`BusState`)

Seven states, evaluated on every `loop()`:

```mermaid
stateDiagram-v2
    [*] --> BOOT_GRACE
    BOOT_GRACE --> SYNCED_ACTIVE : first activity, no faults
    BOOT_GRACE --> CABLE_DISCONNECTED : 30 s with no activity
    BOOT_GRACE --> POLARITY_INVERTED : break detected
    BOOT_GRACE --> NOISY_OR_BAUD_FAULT : framing errors > 5
    BOOT_GRACE --> PARITY_ERROR : parity errors > 5
    SYNCED_ACTIVE --> CABLE_DISCONNECTED : 3 dropped polls, or silent > 5 s (after 1 s debounce)
    SYNCED_ACTIVE --> POLARITY_INVERTED : break detected
    SYNCED_ACTIVE --> NOISY_OR_BAUD_FAULT : framing errors > 10
    SYNCED_ACTIVE --> PARITY_ERROR : parity errors > 5
    SYNCED_ACTIVE --> PROTOCOL_MISMATCH : set_protocol_mismatch(true)
    CABLE_DISCONNECTED --> SYNCED_ACTIVE : activity resumes
    POLARITY_INVERTED --> SYNCED_ACTIVE : fault clears
    NOISY_OR_BAUD_FAULT --> SYNCED_ACTIVE : fault clears
    PARITY_ERROR --> SYNCED_ACTIVE : fault clears
    PROTOCOL_MISMATCH --> SYNCED_ACTIVE : fault clears
```

| State | Entry condition (from `bus_monitor.cpp`) | Meaning |
| :--- | :--- | :--- |
| `BOOT_GRACE` | Uptime < `BOOT_HANDSHAKE_GRACE_MS` (30 s) **and** no activity yet | Unit is still powering up; silence is normal |
| `SYNCED_ACTIVE` | Activity seen, no error limit hit, not silent | Healthy |
| `CABLE_DISCONNECTED` | No activity after grace (`bus_silent`), or `CONSECUTIVE_DROPPED_POLLS_THRESHOLD` (3) unanswered TX (`timeout`), or silence > `BUS_SILENT_THRESHOLD_MS` (5 s) | Wiring or unit power |
| `POLARITY_INVERTED` | Any break-detect. A configured inversion (recipe) is intended and never a fault | Line polarity wrong for this unit |
| `NOISY_OR_BAUD_FAULT` | Framing errors above limit (5 during boot, 10 once active) | Baud mismatch or electrical noise |
| `PARITY_ERROR` | Parity errors > 5 | Parity setting wrong |
| `PROTOCOL_MISMATCH` | `set_protocol_mismatch(true)` (no caller yet, see §6) | Valid bytes, wrong protocol |

**Debounce.** A move *out of* `SYNCED_ACTIVE` into a fault must persist for `FAULT_DEBOUNCE_MS` (1 s) before it is
committed, so a single glitch cannot flap the link. Recovery to `SYNCED_ACTIVE` and `BOOT_GRACE` is immediate. A
fault that begins outside `SYNCED_ACTIVE` is committed at once.

**Dropped polls.** `mark_tx_activity()` arms a `TRANSACTION_TIMEOUT_MS` (1 s) window. A TX with no answer
increments `consecutive_dropped_polls_`; three in a row yield `CABLE_DISCONNECTED` with reason `timeout`.

---

## 3. Component Interaction & Mechanics

### 3.1 Sequence & Event Flow

```mermaid
sequenceDiagram
    autonumber
    participant Drv as Brand Driver (ESPHome)
    participant BM as BusMonitor
    participant HW as UART (ESP32)
    participant Core as OpenHVACCore
    participant TS as TelemetryStreamer
    participant EV as EventDispatcher

    Core->>BM: setup() (mask IDF error interrupts, load + apply recipe)
    loop Cooperative tick
        Core->>BM: loop(boot_time)
        BM->>HW: read + clear interrupt flags (framing, parity, break, FIFO overflow)
        BM->>BM: evaluate BusState, debounce
        opt State changed
            BM-->>EV: link callback (BusLinkEvent)
        end
    end
    Drv->>BM: snoop_tx / snoop_rx (frame bytes)
    Note over Drv,BM: the driver talks to the UART directly; snoop_* only observes
    BM-->>Core: frame callback (BusFrameEvent)
    Core->>TS: on_bus_frame(...)
    BM-->>Core: hvac_online callback (first valid response, latched)
```

### 3.2 Hardware Error Inspection

`BusMonitor::init()` clears `UART_INTR_FRAM_ERR | UART_INTR_PARITY_ERR | UART_INTR_BRK_DET` from the UART's interrupt
*enable* register so the IDF driver's ISR does not consume them. `loop()` then reads the raw interrupt status via
`UART_LL_GET_HW(uart_port_)` / `uart_ll_get_intraw_mask()`, increments the matching `UartErrorCounters` field and clears
the flag it handled. The counters are cumulative, are exposed to telemetry, and the state machine compares them
against fixed limits (`BOOT_FRAMING_ERROR_LIMIT` 5, `ACTIVE_FRAMING_ERROR_LIMIT` 10, `PARITY_ERROR_LIMIT` 5).

### 3.3 Layered Recipes

A recipe is a model-specific **override** of the brand's compiled UART profile. OpenHVAC never auto-flips polarity
(break/framing noise also occurs with baud mismatch or a floating wire); Home Assistant selects a verified recipe.

- **Base.** `hvac_baud_rate`, `hvac_parity`, `hvac_stop_bits` substitutions in `yaml/brands/<brand>.yaml` feed both the
  `uart:` block and `openhvac_core` (required keys, no defaults), which codegens
  `bus().set_compiled_base(baud, parity, stop_bits)`. The base is never written to NVS.
- **Effective profile** = base with each overridden field replaced. With no record it equals the base.
- **`apply_recipe(recipe, mask, ...)`** validates up front (id 1-19 chars, mask in 1..0x1F, no format bits) and rejects
  the whole call otherwise. Only inversion overrides (mask bits 3-4) are supported; baud/parity/stop overrides
  (`UART_FORMAT`, `recipe_caps` bit1) are not implemented yet. It merges, applies live, then persists one record.
- **`reset_config()`** erases the record and applies the **compiled base** live; it returns whether the erase succeeded (the `persisted` of
  `recipe_changed`). `factory_reset` (both scopes) reuses it. The setup flag lives in another NVS namespace (`ohv_setup`), so neither
  `reset_config()` nor the brand-switch erase (`nvs_erase_all` of `hvac_cfg`) can touch it.
- **Load (`setup()`).** Wrong size, magic, version or brand tag -> record not applied (no legacy formats).
- **Brand switch.** A recipe belongs to the brand it was saved under (the CRC-8 brand tag; the host test
  `test_every_brand_slug_has_a_distinct_recipe_tag` and `tests/test_brand_tags.py` guard against two brands sharing a tag).
  The trial boot of the new brand does **not** erase anything: the foreign record is simply never applied, so the new brand runs on
  the compiled base. At the probation commit (the lifecycle's stability callback, one call site:
  `BootReporter::on_image_committed()`), `erase_recipe_of_other_brand()` erases the record (namespace `hvac_cfg`, key `recipe`) if
  and only if it exists and does not belong to the running brand; it returns whether it erased, and then the `recipe_changed`
  event (`source=brand_switch`, the effective state, `persisted=true`; informational, the effective recipe does not change) is latched and the `history` telemetry key `recipe_cleared` is true for this boot. A
  recipe applied from Home Assistant during the 30 s trial carries the new brand's tag and survives. No history kind is involved,
  so the cleanup is self-healing. Host tests: `test_erase_recipe_of_other_brand_only_erases_a_foreign_record`,
  `test_recipe_applied_during_the_trial_survives_the_commit`.
- **Faults.** `POLARITY_INVERTED` / `polarity_reversed` come from break-detect errors only, so an inverted recipe on a
  healthy bus reports `synced`.

### 3.4 Keeping the Recipe Applied

Third-party climate drivers re-initialize the UART during their own recovery, which would clear a configured
inversion. The linker-level `UartSandbox` re-applies the active inversion mask after such calls and also redirects
mis-targeted UART0 requests to the HVAC UART. Full behavior: [`uart_sandbox.md`](uart_sandbox.md).

> **Documentation drift:** `AGENTS.md` §2 and a comment in `yaml/board/esp32_4mb.yaml` call the HVAC UART "UART2". The code
> (`UartSandbox::DESIGNATED_HVAC_UART`, `UART_NUM_1`) is authoritative on `GPIO16/17`.

---

## 4. Hardware & Memory Constraints

| Constraint | Budget / Value | Rationale & Enforcement |
| :--- | :--- | :--- |
| **Pins (rev 1.0)** | RX `GPIO16`, TX `GPIO17` on `UART_NUM_1`, via level shifter, normal bias | UART0 (`GPIO1/3`) is reserved for console and jig and is guarded by `UartSandbox` |
| **Execution context** | Main loop, cooperative | Polling flags and a few comparisons; no blocking |
| **Heap** | None in steady state | Counters and stats are fixed-size structs; `std::string recipe` is bounded to 19 chars |
| **NVS writes** | One 32-byte blob, only on `apply_recipe` | Never written from `loop()`; protects flash wear |
| **RTC memory** | Not used | |
| **Interrupt context** | Error flags are polled from the main loop | The monitor masks the corresponding interrupt enables instead of installing its own ISR |

### 4.1 Recipe Record (`HvacRecipeRecord`)

Exactly one 32-byte packed struct (enforced by `static_assert`), stored under NVS namespace `hvac_cfg`, key `recipe`:

```cpp
struct __attribute__((packed)) HvacRecipeRecord {
  uint8_t  magic;                        // 0x52 'R'
  uint8_t  recipe_ver;                   // CURRENT_RECIPE_VER = 1
  uint16_t poll_ms;                      // polling interval (clamped by clamp_poll_interval)
  uint32_t baud;
  uint32_t flags;                        // see below
  char     recipe[MAX_RECIPE_NAME_LEN];  // 20 bytes: 19 chars + NUL
};
```

```
flags bit 0      inv_rx      (override value)
flags bit 1      inv_tx
flags bits 2-3   parity      (0 none, 1 even, 2 odd)
flags bit 4      stop_bits   (0 = 1 stop bit, 1 = 2 stop bits)
flags bits 5-7   reserved    (flow control, RS-485 direction)
flags bit 8      override baud        flags bit 11  override inv_rx
flags bit 9      override parity      flags bit 12  override inv_tx
flags bit 10     override stop_bits
flags bits 13-23 reserved
flags bits 24-31 CRC-8 (poly 0x07) of the brand slug the record was saved under (`OPENHVAC_BRAND`)
```

`CURRENT_RECIPE_VER` is 2. `poll_ms` stays in the record for compatibility but is not part of the recipe contract.
The HA override mask (`apply_hvac_recipe.overrides`: bit0 baud, bit1 parity, bit2 stop_bits, bit3 inv_rx, bit4 inv_tx)
maps to flags bits 8-12.

---

## 5. Public API Specification & Usage

### 5.1 Orchestration

```cpp
void BusMonitor::setup();                       // from OpenHVACCore::wire_subsystems()
void BusMonitor::loop(uint32_t boot_time_ms);   // every cooperative tick (skipped in safe recovery)
```

### 5.2 Queries and configuration

```cpp
BusState get_state() const;                     // current verdict
BusLinkEvent get_link_event() const;            // {connected, polarity_inverted, reason, status}
const UartErrorCounters &get_error_counters() const;
bool is_hvac_online() const;                    // latched on first valid response

void set_compiled_base(uint32_t baud, uint8_t parity, uint8_t stop_bits);  // codegen; parity 0 N / 1 E / 2 O
void set_brand(const std::string &brand);       // codegen; brand tag for the record
bool apply_recipe(const std::string &recipe, uint8_t overrides_ha_mask, uint32_t baud, uint8_t parity,
                  uint8_t stop_bits, bool inv_rx, bool inv_tx);   // false = rejected, nothing changed
bool reset_config();                            // erase record, apply compiled base; true when the erase succeeded

// Telemetry accessors
const std::string &get_recipe_id() const;       // "" on base
const char *get_recipe_source() const;          // "compiled" | "nvs"
uint8_t get_recipe_override_mask() const;       // HA layout
uint8_t get_uart_cfg_flags() const;             // effective: bit0 inv_rx, bit1 inv_tx, bit2-3 parity, bit4 2 stop bits
uint32_t get_effective_baud() const;
```

Home Assistant services (`yaml/services/common.yaml`): `apply_hvac_recipe(recipe, overrides, baud, parity, stop_bits,
inv_rx, inv_tx)` and `reset_hvac_config()`. Telemetry: `static.recipe_caps` (bit0 `LAYERED`); `bus` and `live` carry
`recipe`, `recipe_src`, `recipe_ovr`, `uart_cfg`, `baud`.

### 5.3 YAML integration

Frames reach observability through callbacks wired in `OpenHVACCore::wire_subsystems()`; brand YAML supplies the
defaults and the diagnostic tags:

```yaml
substitutions:
  hvac_protocol_port: "CN105"
  hvac_diagnostic_tags: "CN105,CN105_CONN,FSM,STATUS"
```

```yaml
sensor:
  - platform: template
    name: "HVAC Framing Errors"
    lambda: 'return id(core_system)->bus().get_framing_errors();'
```

---

## 6. Known Decoupling Opportunities & Future Improvements

- **Mixed concerns in `BusMonitor`.** It owns UART interrupt access, the state machine and recipe application.
  Splitting a hardware-facing `UartErrorReader` from a pure `BusStateEvaluator(stats, errors, now) -> BusState`
  would make the evaluator host-testable without any UART stub.
- **`PROTOCOL_MISMATCH` is currently unreachable.** `set_protocol_mismatch()` has no caller under `components/`,
  so nothing ever enters that state. Either wire it from the driver layer (with a decay or explicit clear so a stale
  `true` cannot pin the verdict) or remove the state.
- **Format overrides (`UART_FORMAT`).** Baud/parity/stop overrides are rejected until `UartSandbox` rewrites
  `uart_param_config` / `uart_set_baudrate` for the HVAC UART, because drivers re-initialise the UART and would
  undo them. Only the inversion mask survives re-init today.
- **Link events are emitted from `loop()`** on state change only; there is no periodic re-emission, so a late
  subscriber learns the state through `get_link_event()` rather than a replay.
- **Register.** Open items from this spec are tracked in [`architecture_audit_status.md`](architecture_audit_status.md).
