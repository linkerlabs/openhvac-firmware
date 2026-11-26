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
3. Apply the electrical profile (baud, parity, stop bits, line inversion) the connected unit needs, persist it
   atomically, and keep third-party drivers from silently undoing it.

### 1.2 Boundary Guardrails

- **Strictly owns**
  - UART error counters and the raw interrupt-flag inspection (`UART_LL_GET_HW`).
  - The bus state machine and its debounce.
  - The 32-byte recipe record in NVS namespace `hvac_cfg`, key `recipe`.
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
        -HvacProtocolConfig hvac_cfg_
        +loop(boot_time_ms)
        +snoop_rx(data, len)
        +snoop_tx(data, len)
        +reconfigure(cfg) bool
        +get_link_event() BusLinkEvent
    }
    class HvacConfigManager {
        <<static>>
        +load(cfg) bool
        +save(cfg) bool
        +reset_defaults() bool
        +apply_uart_hardware(port, cfg) bool
        +apply_inversion(port, inv_rx, inv_tx) bool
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
    SYNCED_ACTIVE --> POLARITY_INVERTED : break detected or inv_rx set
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
| `POLARITY_INVERTED` | Any break-detect, or `inv_rx` configured and activity seen | Line polarity wrong for this unit |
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

### 3.3 Deterministic Recipe-Driven Polarity

Some brands (for example Hisense) ship models with inverted line polarity. OpenHVAC does **not** auto-flip
polarity heuristically: break/framing noise also occurs with baud mismatch, a slow-booting unit or a floating
wire, so autonomous flipping produces false positives. Instead:

1. Home Assistant (or the user) selects a verified recipe, supplying `(baud, parity, stop_bits, inv_rx, inv_tx, poll_ms)`.
2. `HvacConfigManager` validates it and commits it as one atomic NVS record.
3. `BusMonitor::reconfigure()` applies it through `HvacConfigManager::apply_uart_hardware()` (baud, parity, stop bits, inversion) and publishes the inversion mask to `UartSandbox`.
4. `POLARITY_INVERTED` is a **diagnostic hint** shown to the user, not an automatic fix.

### 3.4 Keeping the Recipe Applied

Third-party climate drivers re-initialize the UART during their own recovery, which would clear a configured
inversion. The linker-level `UartSandbox` re-applies the active inversion mask after such calls and also redirects
mis-targeted UART0 requests to the HVAC UART. Full behavior: [`uart_sandbox.md`](uart_sandbox.md).

> **Documentation drift:** `AGENTS.md` §2 and a comment in `yaml/board/rev1_0.yaml` call the HVAC UART "UART2". The code
> (`UartSandbox::DESIGNATED_HVAC_UART`, `UART_NUM_1`) is authoritative on `GPIO16/17`.

---

## 4. Hardware & Memory Constraints

| Constraint | Budget / Value | Rationale & Enforcement |
| :--- | :--- | :--- |
| **Pins (rev 1.0)** | RX `GPIO16`, TX `GPIO17` on `UART_NUM_1`, via level shifter, normal bias | UART0 (`GPIO1/3`) is reserved for console and jig and is guarded by `UartSandbox` |
| **Execution context** | Main loop, cooperative | Polling flags and a few comparisons; no blocking |
| **Heap** | None in steady state | Counters and stats are fixed-size structs; `std::string recipe` is bounded to 19 chars |
| **NVS writes** | One 32-byte blob, only on explicit reconfigure | Never written from `loop()`; protects flash wear |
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
flags bit 0     inv_rx     (0 normal, 1 inverted)
flags bit 1     inv_tx     (0 normal, 1 inverted)
flags bits 2-3  parity     (0 none/8N1, 1 even/8E1, 2 odd/8O1)
flags bit 4     stop_bits  (0 = 1 stop bit, 1 = 2 stop bits)
flags bits 5-31 reserved   (flow control, RS-485 direction)
```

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
bool reconfigure(const HvacProtocolConfig &cfg);// apply + persist recipe
void reset_config();                            // wipe NVS recipe, back to compiled defaults
```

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
- **Three `reconfigure()` overloads** with positional integer parameters invite argument-order bugs; callers
  should converge on the `HvacProtocolConfig` overload.
- **Link events are emitted from `loop()`** on state change only; there is no periodic re-emission, so a late
  subscriber learns the state through `get_link_event()` rather than a replay.
- **Register.** Open items from this spec are tracked in [`architecture_audit_status.md`](architecture_audit_status.md).
