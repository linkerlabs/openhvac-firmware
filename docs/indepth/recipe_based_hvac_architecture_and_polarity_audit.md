# Module Specification: Dynamic Recipe Runner & UartSandbox Architecture

> **Standardized Module Specification for OpenHVAC Firmware**  
> *Conforms to the OpenHVAC Architecture Standard defined in `docs/indepth/MODULE_TEMPLATE.md`.*

---

## 1. Domain Identity & Bounded Context

| Attribute | Specification |
| :--- | :--- |
| **Module Name** | `DynamicRecipeRunner` & `UartSandbox` Invariant Defense |
| **Header File** | `components/openhvac_core/modules/hvac_config.h` & `uart_sandbox.h` |
| **Source File** | `components/openhvac_core/modules/hvac_config.cpp` & `uart_sandbox.cpp` |
| **Domain Scope** | *Physical Comm Bus Configuration, Silicon Peripheral Protection, HVAC Driver Super-ordination* |
| **Mediator Accessor** | `core.bus().get_config()`, `core.bus().reconfigure()` |
| **Primary Consumer(s)** | Third-Party HVAC Drivers (CN105, Hisense, Daikin), Home Assistant Integration (`ha-openhvac`), ESPHome Native API |

### 1.1 Architectural Purpose & Root Insights
In commercial smart HVAC controller platforms, physical serial communication parameters (baud rate, parity, stop bits, and signal polarity) cannot be managed via static compile-time hardcoding or fragile runtime heuristic "self-healing" guessing algorithms:
1. **The Fallacy of Autonomous Polarity Guessing**:
   Framing errors (`UART_INTR_FRAM_ERR`) and break conditions (`UART_INTR_BRK_DET`) are symptomatically ambiguous. They are triggered not just by inverted line polarity, but by baud rate mismatches (e.g. 2400 vs 9600), parity differences (8N1 vs 8E1 vs 8E2), unseated or floating cables picking up 50/60Hz EMI, or slow indoor unit CPU initialization (10–15s boot latency). Blindly flipping polarity registers upon framing errors traps devices in corrupted states and poisons flash storage.
2. **The Anti-Pattern of Hardcoding Recipes in Firmware**:
   Hardcoding static tables of HVAC brands and models inside C++ firmware creates rigid software coupling. Every newly discovered AC model, baud rate variation, or field wiring quirk would require recompiling and flashing new firmware. Furthermore, pushing protocol recipes down into hardware factory jigs needlessly couples manufacturing test fixtures to HVAC software lifecycles.
3. **The Anti-Pattern of Factory Jig Recipe Provisioning**:
   The hardware test jig (RP2040 Jig) must remain 100% protocol-agnostic, testing only physical hardware rails (3.3V, 5V, 12V), ADC calibration, and burning hardware identity eFuses.

### 1.2 The Solution: The "Generic Recipe Runner" Pattern
The **Generic Recipe Runner Pattern** establishes a clean, decoupled hierarchy:
* **The Brain & Catalog (Home Assistant `ha-openhvac`)**: Maintains the dynamic, rich database of HVAC models, transceiver wiring topologies, and physical profiles (`compatibility.json`). It provides user-friendly UI selection and pushes fully resolved physical parameter tuples (`recipe_slug`, `baud`, `parity`, `stop_bits`, `inv_rx`, `inv_tx`, `poll_ms`) over the ESPHome Native API.
* **The Engine & Enforcer (ESP32 Firmware)**: Contains **zero hardcoded brand recipe tables**. It acts strictly as a parameter-validating execution engine and hardware protector:
  1. Validates physical bounds (baud 1200–115200, parity 0–2, stop bits 1–2, inversion 0–1).
  2. Atomically commits the parameters into User NVS (`"hvac_cfg"`) in a single 32-byte flash slot (`HvacRecipeRecord`).
  3. Applies the parameters directly to ESP32 UART hardware registers (`uart_set_line_inverse`).
  4. Enforces the active configuration at the linker level via `UartSandbox`, preventing third-party driver recovery routines from stripping hardware line inversion.

### 1.3 Boundary Guardrails (What It Owns vs. What It Must NOT Touch)
- **Strictly Owns**:
  - Atomic serialization and deserialization of the 32-byte `HvacRecipeRecord` in User NVS (`"hvac_cfg"`).
  - Validation and clamping of incoming dynamic parameters from the Native API.
  - Silicon register configuration for baud rate, parity, stop bits, and hardware line inversion (`uart_set_line_inverse`).
  - Linker-level interception (`-Wl,--wrap`) of ESP-IDF UART functions to protect console `UART0` and re-assert active line inversion when guest libraries call `uart_set_pin`.
  - Clean out-of-the-box fallback: when NVS is empty, zero register overrides occur, allowing third-party compiled defaults to run directly.
- **Strictly Delegated / Out of Bounds**:
  - **No Hardcoded Recipe Database in C++**: The firmware must never maintain a static dictionary of HVAC models or brand names.
  - **No Manufacturing Jig Coupling**: The RP2040 Factory Jig must remain strictly protocol-agnostic.
  - **No Blind Heuristic Toggling**: Firmware must never autonomously flip polarity registers based on unverified framing errors.
  - **No Protocol Decoding Inside Core**: Parsing HVAC climate packets belongs strictly to the guest component.
  - **No Third-Party Source Patching**: External component repositories (`echavet`, `akrabi`, `asund`) must remain clean and un-forked.

---

## 2. Architecture & State Model

### 2.1 Component Architecture Diagram

```mermaid
flowchart TD
    subgraph HA ["Home Assistant / ha-openhvac (The Brain & Catalog)"]
        COMPAT[("AC Compatibility Matrix<br/>(compatibility.json)")]
        UI["User UI: Model / Transceiver Selector<br/>e.g. 'Hisense AEH-W4 (Inverted)'"]
        HA_SVC["ESPHome Native API Caller<br/>reconfigure_hvac_protocol(...)"]
        
        COMPAT --> UI
        UI -->|"Resolves & pushes tuple:<br/>(slug, baud, parity, stop, inv_rx, inv_tx, poll_ms)"| HA_SVC
    end

    subgraph CORE ["ESP32 Firmware Core (Generic Execution Engine)"]
        API_SVC["Native API Service Handler<br/>(yaml/services/common.yaml)"]
        VAL["Parameter Validator & Clamper<br/>(Baud 1200-115200, Parity 0-2, Stop 1-2)"]
        NVS_MGR["HvacConfigManager<br/>(Single 32-byte atomic slot)"]
        NVS[("User NVS (0x9000)<br/>namespace: 'hvac_cfg'<br/>key: 'recipe'")]
        
        API_SVC --> VAL
        VAL --> NVS_MGR
        NVS_MGR --> NVS
    end

    subgraph KERNEL ["Silicon & Linker Kernel Boundary"]
        SB["UartSandbox (__wrap_uart_*)<br/>• Blocks Console Hijacking (UART0 -> UART1)<br/>• Holds active_inversion_mask<br/>• Re-asserts inversion after uart_set_pin"]
        HW["ESP32 UART_NUM_1 Peripheral<br/>GPIO Matrix & Line Inverse Registers"]
        GUEST["Third-Party HVAC Driver<br/>(CN105 / Hisense / Daikin)<br/>Calls uart_param_config / uart_set_pin"]
        
        VAL -->|"Applies Registers & Sets Mask"| SB
        SB --> HW
        GUEST -->|"Intercepted at Link Time"| SB
    end

    HA_SVC -- "Port 6053 (ESPHome Native API)" --> API_SVC
```

### 2.2 Lifecycle & Configuration Precedence Model

```mermaid
stateDiagram-v2
    [*] --> FACTORY_CLEAN : Flashed by Hardware Jig
    note right of FACTORY_CLEAN
        RP2040 Jig burns eFuse & tests rails.
        NVS partition is 100% clean (no recipe).
    end note

    FACTORY_CLEAN --> BOOT_DEFAULT : Device Boots Target Brand
    note right of BOOT_DEFAULT
        HvacConfigManager::load() == false.
        Third-party driver YAML defaults rule (e.g. 9600 8N1, Normal).
        Zero configuration required for standard units.
    end note

    BOOT_DEFAULT --> ACTIVE_SYNCED : Valid Frames Received
    
    BOOT_DEFAULT --> DIAGNOSTIC_FAULT : Framing Errors (> 5 in 10s)
    note right of DIAGNOSTIC_FAULT
        Firmware flags "bus_status: framing_fault" in telemetry.
        Does NOT blindly flip pins.
        Home Assistant displays actionable alert to user.
    end note

    DIAGNOSTIC_FAULT --> RECIPE_INJECTED : User / HA pushes Dynamic Recipe
    note right of RECIPE_INJECTED
        HA calls reconfigure_hvac_protocol().
        Firmware validates tuple & commits 32B to NVS.
        Applies uart_set_line_inverse().
        UartSandbox locks inversion against guest re-inits.
    end note

    RECIPE_INJECTED --> ACTIVE_SYNCED : Valid Frames Received (Healed)
    
    RECIPE_INJECTED --> BOOT_DEFAULT : User resets NVS to defaults
```

---

## 3. Component Interaction & Mechanics

### 3.1 Sequence Flow: Dynamic Injection vs. Third-Party Driver Recovery

The sequence below illustrates how a dynamic recipe injected from Home Assistant survives low-level third-party driver reconnections:

```mermaid
sequenceDiagram
    autonumber
    participant HA as Home Assistant (ha-openhvac)
    participant Core as OpenHVACCore (BusMonitor)
    participant NVS as User NVS (hvac_cfg)
    participant SB as UartSandbox (__wrap)
    participant IDF as ESP-IDF Driver (__real)
    participant Guest as Third-Party Driver (CN105/Hisense)
    participant HW as Silicon UART1 & GPIO Matrix

    Note over HA: User selects "Hisense Inverted" in HA UI
    HA->>Core: reconfigure_hvac_protocol("hisense_inv", ver=1, baud=9600, parity=0, stop=1, inv_rx=1, inv_tx=1, poll=1000)
    Core->>Core: Validate & clamp parameters
    Core->>NVS: Commit 32-byte atomic HvacRecipeRecord
    Core->>HW: uart_set_line_inverse(UART_NUM_1, RXD_INV | TXD_INV)
    Core->>SB: UartSandbox::set_active_inversion_mask(RXD_INV | TXD_INV)
    Note over HW: Silicon registers configured: Inverted mode active!

    Note over Guest: Communication drops / timeout triggers recovery
    Guest->>SB: force_low_level_uart_reinit() -> uart_set_pin(port=0, tx=17, rx=16)
    Note over SB: Redirection Check: Port 0 -> Port 1 (HVAC)
    SB->>IDF: __real_uart_set_pin(UART_NUM_1, tx=17, rx=16)
    IDF->>HW: esp_rom_gpio_connect_out_signal(..., out_inv=false)
    IDF->>HW: esp_rom_gpio_connect_in_signal(..., in_inv=false)
    Note over HW: DANGER: IDF just wiped line inversion in silicon!
    IDF-->>SB: Returns ESP_OK

    Note over SB: SANDBOX INVARIANT ENFORCEMENT:
    SB->>SB: Check s_active_inversion_mask != 0
    SB->>HW: uart_set_line_inverse(UART_NUM_1, s_active_inversion_mask)
    Note over HW: Inversion instantly restored in GPIO Matrix!
    SB-->>Guest: Returns ESP_OK

    Guest->>HW: Serial transmission continues with correct polarity
    HW-->>Guest: Packets decode cleanly!
```

---

### 3.2 Audit Against Third-Party HVAC Libraries

A rigorous audit of OpenHVAC’s integration targets was conducted against upstream driver behaviors:

#### 1. Hisense AC (`akrabi/hisense_ac_esphome` & `Druidblack/AC-Hisense`)
* **Physical Spec**: 9600 baud, 8 data bits, no parity (`NONE`), 1 stop bit.
* **The Polarity Split in the Field**:
  * **Hisense Standard**: Direct TTL connections or standard RS-485 transceiver modules (MAX3485) wired $A \to A, B \to B$. Idle is HIGH ($3.3\text{V}$), active pulses are LOW ($0\text{V}$).
  * **Hisense Inverted**: Common in AEH-W4 module slots where transceiver polarities are inverted or differential $A/B$ pairs are reversed by installers. Idle rests at $0\text{V}$, causing standard UART receivers to register a permanent `BREAK` condition.
* **Our Dynamic Architecture Posture**:
  * Out of the box, `yaml/brands/hisense.yaml` boots into standard mode (`inv=0`).
  * If the unit/wiring is inverted, Home Assistant pushes `{slug: "hisense_inv", baud: 9600, parity: 0, stop_bits: 1, inv_rx: 1, inv_tx: 1, poll_ms: 1000}`.
  * The third-party component's code (`ac_hi.cpp` or `hisense_ac.cpp`) requires zero modifications.

#### 2. Mitsubishi Electric CN105 (`echavet/MitsubishiCN105ESPHome`)
* **Physical Spec**: 2400 baud, 8 data bits, `EVEN` parity, 1 stop bit. Normal-biased 5V TTL.
* **Driver Behavior**: Invokes `force_low_level_uart_reinit()` on communication drops.
* **Our Dynamic Architecture Posture**:
  * `UartSandbox` auto-redirects port 0 calls to `UART_NUM_1`.
  * If an inverted level-shifter recipe was injected by HA, `__wrap_uart_set_pin()` re-asserts `s_active_inversion_mask` immediately after `__real_uart_set_pin()` returns, neutralizing the driver's inversion-clearing side effect.

#### 3. Daikin S21 (`asund/esphome-daikin-s21` / `revk/Faikin`)
* **Physical Spec**: 2400 baud, 8 data bits, `EVEN` parity, 2 stop bits.
* **Hardware Split**: OEM adapters are normal-biased; Faikin/open-source FET level shifters are inverted.
* **Our Dynamic Architecture Posture**:
  * Clean NVS boots `daikin_s21_std` (`stop=2, inv=0`).
  * Faikin hardware users apply `{slug: "daikin_faikin", baud: 2400, parity: 1, stop_bits: 2, inv_rx: 1, inv_tx: 1}` from Home Assistant.

---

## 4. Hardware & Memory Constraints

| Constraint | Budget / Value | Rationale & Safety Enforcements |
| :--- | :--- | :--- |
| **Execution Context** | Main Loop / Sandbox Wrapper | Zero FreeRTOS task blocking; wrapper overhead $< 5\mu\text{s}$. |
| **Stack Allocation** | $< 160\text{ bytes}$ | Diagnostic banners emit via `fputs(buf, stdout)` adhering to the ESP-IDF nano-format limit ($< 256\text{B}$). |
| **Heap Utilization** | Zero Dynamic Heap | `HvacRecipeRecord` is a fixed 32-byte compile-time struct. No dynamic string allocations in core loop. |
| **NVS Flash Writes** | Zero Speculative Writes | Flash writes occur strictly upon deliberate recipe injection (`reconfigure_hvac_protocol`). |
| **Flash Endurance** | $> 100,000\text{ cycles}$ | Single-slot 32-byte atomic transaction prevents flash sector fragmentation. |
| **Hardware Port Lock** | `UART_NUM_1` strictly | Hardware `UART_NUM_0` permanently reserved for system log & factory flasher. |

---

## 5. Public API Specification & Testing Plan

### 5.1 Native API Service Interface
```yaml
# In yaml/services/common.yaml
api:
  services:
    - service: reconfigure_hvac_protocol
      variables:
        recipe: string
        recipe_ver: int
        baud: int
        parity: int
        stop_bits: int
        inv_rx: int
        inv_tx: int
        poll_ms: int
      then:
        - lambda: |-
            id(core_system)->bus().reconfigure(recipe, recipe_ver, baud, parity, stop_bits, inv_rx, inv_tx, poll_ms);

    - service: reset_hvac_config
      then:
        - lambda: |-
            id(core_system)->bus().reset_config();
```

### 5.2 32-Byte Atomic Storage Struct
```cpp
// In components/openhvac_core/modules/hvac_config.h
struct __attribute__((packed)) HvacRecipeRecord {
  uint8_t  magic;                        // 0x52 ('R' for Recipe)
  uint8_t  recipe_ver;                   // Schema version (1)
  uint16_t poll_ms;                      // Polling interval in ms (2 bytes)
  uint32_t baud;                         // Baud rate: 2400, 4800, 9600, etc. (4 bytes)
  uint32_t flags;                        // 32-bit aggregate bitfield (4 bytes)
  char     recipe[MAX_RECIPE_NAME_LEN];  // Recipe slug string (20 bytes)
};
static_assert(sizeof(HvacRecipeRecord) == 32, "HvacRecipeRecord must be exactly 32 bytes for 1 NVS slot");
```

### 5.3 Concrete Proving Ground: Hisense Dual-Recipe Verification

Initial end-to-end verification of the recipe runner architecture is executed on the **Hisense brand target**, evaluating both standard and inverted line states without hardcoding recipes in firmware:

```mermaid
flowchart TD
    TEST_START["Start Hisense Proving Ground Test"] --> STEP1["1. Boot Clean Target (yaml/brands/hisense.yaml)"]
    STEP1 --> VERIFY_DEF["Verify NVS clean; Hardware UART1 at 9600 8N1 Normal (inv=0)"]
    
    VERIFY_DEF --> STEP2["2. Connect Non-Inverted Unit"]
    STEP2 --> CHECK_OK["Verify zero framing errors; packets decode cleanly"]
    
    CHECK_OK --> STEP3["3. Inject Physical Inversion (Reverse A/B Lines or Invert Transceiver)"]
    STEP3 --> DETECT_FAULT["Watchdog collects framing errors; surfaces diagnostic alert in HA"]
    
    DETECT_FAULT --> STEP4["4. HA Pushes Inverted Recipe Tuple over Native API"]
    STEP4 --> VERIFY_NVS["Verify 32B blob committed to 'hvac_cfg'; inv_rx=1, inv_tx=1 applied"]
    
    VERIFY_NVS --> STEP5["5. Trigger Guest Driver Reinit (Simulate Timeout)"]
    STEP5 --> VERIFY_SB["Verify UartSandbox catches uart_set_pin and re-asserts RXD_INV | TXD_INV"]
    
    VERIFY_SB --> TEST_PASS["PROVING GROUND PASSED: Robust active communication"]
```

---

## 6. Known Decoupling Opportunities & Future Improvements

1. **Current Decoupling Posture**:
   `UartSandbox` statically encapsulates `s_active_inversion_mask` as a silicon-level scalar. When `HvacConfigManager::apply_inversion()` or `apply_uart_hardware()` executes, it directly calls `UartSandbox::set_active_inversion_mask()`. This completely decouples the GNU linker wrapper from `OpenHVACCore` and ESPHome C++ object models.
2. **Firmware Telemetry Feedback Loop**:
   When framing errors cross thresholds (`errors.framing > 5`), `SystemEvaluator` flags `bus_status: "framing_fault"`. Home Assistant consumes this state and renders an actionable notification with a direct "Invert Bus Polarity" button, closing the diagnostic loop without autonomous guessing.
