# Module Specification: UART Sandbox (Peripheral Protection)

> Linker-level guard that keeps third-party HVAC drivers away from the console UART and system GPIOs, and keeps the
> active polarity recipe from being undone.
> Bus state and recipes: [`hvac_bus_monitor_and_recipes.md`](hvac_bus_monitor_and_recipes.md).
> Origin incident and upstream report: [`../reference/upstream_cn105_uart0_collision.md`](../reference/upstream_cn105_uart0_collision.md).

---

## 1. Domain Identity & Bounded Context

| Attribute | Specification |
| :--- | :--- |
| **Module Name** | `UartSandbox` (static class) plus `__wrap_*` linker shims |
| **Source Files** | `components/openhvac_core/modules/hvac/uart_sandbox.{h,cpp}` |
| **Build wiring** | `components/openhvac_core/__init__.py` adds `-Wl,--wrap=<symbol>` for each wrapped call |
| **Domain Scope** | Peripheral isolation (UART0 console, system GPIOs, HVAC UART polarity) |
| **Mediator Accessor** | None. It is link-time infrastructure, not a runtime object owned by `OpenHVACCore` |
| **Tests** | `tests/cpp/test_uart_sandbox.cpp` (the pure decision functions), `test_bus_gate.cpp` (the bus gate) |

### 1.1 Architectural Purpose

The board has exactly two hardware UARTs, and each has a single owner:

| UART | Pins | Owner |
| :--- | :--- | :--- |
| `UART_NUM_0` | `GPIO1` TX / `GPIO3` RX, 115200 | System console and factory flasher |
| `UART_NUM_1` | `GPIO17` TX / `GPIO16` RX | The one HVAC bus |

Third-party climate libraries are written for generic boards and sometimes target the wrong port. Rejecting such a
call with an error is worse than redirecting it, because the driver's recovery logic then never succeeds (for
example it can never restore 2400 baud). Since this board has only one HVAC port, any non-console serial request can
only have been meant for it, so the sandbox **redirects instead of refusing**, and guards the console.

### 1.2 Boundary Guardrails

- **Strictly owns**
  - The bus gate: no pin is connected to the HVAC UART on a board that may not use the bus (section 2.3).
  - The decision functions `resolve_target_uart_for_*` and `is_*_permitted`.
  - The active inversion mask (`s_active_inversion_mask`).
  - The redirect/block counters.
- **Strictly delegated / out of bounds**
  - Deciding which board may use the bus: `evaluate_hvac_bus()` in the hardware module.
  - Choosing the recipe or inversion values: `BusMonitor` / `HvacConfigManager` (this module only *stores* the mask).
  - Protocol or framing logic of any brand driver.
  - Reporting: counters are exposed via getters; printing is limited to one `[OPENHVAC SANDBOX]` console line per event.

---

## 2. Architecture & State Model

### 2.1 Wrapped Calls

| Wrapped IDF symbol | Behavior |
| :--- | :--- |
| `uart_param_config` | A request for UART0 passes through only if it is console-style (115200, no parity). Anything else for UART0, and **any request for a UART other than UART0**, is **redirected** to the HVAC UART |
| `uart_set_baudrate` | Same rule; UART0 keeps only 115200 |
| `uart_set_pin` | First the bus gate (section 2.3). Then: UART0 keeps only pins `1`/`3` (or no-change); other pin sets for UART0 are **redirected** to the HVAC UART, remapping TX `1` to `17` and RX `2`/`3` to `16`. On the HVAC UART, assigning protected system pins (`1, 3, 2, 33`) is **rejected** with `ESP_ERR_INVALID_ARG`. After a successful set, a non-zero inversion mask is re-applied |
| `uart_set_line_inverse` | A request to clear inversion (`mask == 0`) while a recipe mask is active re-applies the recipe mask |
| `uart_driver_delete` | Deleting the UART0 console driver is **blocked**; allowed on the HVAC UART |
| `gpio_reset_pin` | Protected system pins (`1, 3, 2, 33`) and HVAC pins (`16, 17`) are **not** reset; returns `ESP_OK` so the driver's recovery sequence proceeds without a line glitch |

```mermaid
flowchart TD
    A[Driver calls uart_* / gpio_reset_pin] --> B{Wrapped by --wrap}
    B --> C[__wrap_*]
    C --> D{UART0 with non-console params, or a non-UART0 port?}
    D -- yes --> E[Redirect to HVAC UART, count, log one line]
    D -- no --> F{Console UART0 teardown or protected pin?}
    F -- yes --> G[Block or neutralize, count, log]
    F -- no --> H[__real_* pass-through]
    E --> H
    H --> I{Inversion mask active and call could clear it?}
    I -- yes --> J[Re-apply mask]
    I -- no --> K[Done]
    J --> K
```

### 2.2 Defense Layers

| Layer | Where | What it does |
| :--- | :--- | :--- |
| 1. Proactive | `yaml/brands/mitsubishi.yaml` `on_boot` (priority 800) | Calls `set_uart_port(1)` so the CN105 driver never infers port 0. CN105-specific, because only that class has the setter |
| 2. Universal | `UartSandbox` linker wrappers | Catches and redirects regardless of brand, so a brand that lacks Layer 1 is still safe |

### 2.3 Bus gate

A board that is not known in full must not drive the HVAC bus
([which board may use the bus](../07-hardware-and-factory.md#which-board-may-use-the-bus)).

- **Why here.** ESPHome sets up its UART at priority `BUS` (1000), before `openhvac_core` (priority `HARDWARE`, 800).
  A check in the core would come after the pins were already connected. `uart_set_pin` is the one call that connects them,
  so the gate sits in its wrapper (`UartSandbox::set_pin()`).
- **What it decides from.** `device_bus_verdict()` resolves `device_identity()` if nothing has yet. The core uses the same
  object later, so eFuse and `factory_data` are read once. The gate does not depend on the core.
- **What a refused call does.** It applies to every call that targets the HVAC UART, direct or redirected from UART0. The
  real function is not called, no pin is connected, the call returns `ESP_OK`, a counter goes up and one console line is
  printed the first time. An error would make ESPHome mark the UART failed, and libraries retry.
- **The console is not touched.** A UART0 call with the console pins passes without reading the identity.
- **Effect on the pins.** `GPIO16` and `GPIO17` stay as they are after reset (not driven by the ESP32); `gpio_reset_pin` on
  them is blocked anyway. The UART driver is installed and configured, but its signals reach no pin.

---

## 3. Component Interaction & Mechanics

### 3.1 The Incident That Created It

During bring-up on the production test fixture, the target intermittently boot-looped:

1. The CN105 driver missed its handshake and called `force_low_level_uart_reinit()`.
2. The upstream `climate.py` derives the UART port from the **YAML list index** of the `uart:` block. With a single
   block that index is 0, although ESPHome had placed the HVAC UART on `UART_NUM_1` to avoid the logger on UART0.
3. The driver reconfigured **UART0**: the console showed framing errors and breaks, and the device crashed
   (`rst:0xc`) three times within 30 s. That tripped the OTA bootloop guard and rolled back the slot.
4. At the same moment a telemetry request for the old composite `all` slice (1040 B) was in flight; it crossed the
   1024 B budget and is the reason slices are now split and each is bounded (see
   [`telemetry_and_diagnostics.md`](telemetry_and_diagnostics.md) §3.3).

### 3.2 Pull-Up Edge Case on the Test Fixture

Separately, the fixture's mock RX line rested at 0 V instead of the UART idle level (mark, high). A
permanently low line reads as an endless start bit and yields framing errors on most bytes.

- **Do not add software pull-ups to `yaml/board/esp32_4mb.yaml`.** The Rev 1.0 PCB already has hardware pull-ups on
  `GPIO16` and `GPIO17` at the level shifter.
- The fix belongs on the fixture: enable the internal pull-up on the fixture's RX pin.

### 3.3 Inversion Preservation

Third-party code frequently re-runs `uart_set_pin`/`uart_set_line_inverse` during its own recovery, which would clear
a recipe's inversion. `BusMonitor`/`HvacConfigManager` publish the mask with `set_active_inversion_mask()`; the
wrappers re-apply it after any call that could have cleared it.

### 3.4 Reference Recipes Per Integration

Recipes are supplied by Home Assistant; the firmware ships a brand default and never guesses polarity. These are
the field-known variants the sandbox must keep intact:

| Integration | Default (YAML) | Known field variant (pushed by HA) |
| :--- | :--- | :--- |
| Mitsubishi CN105 | 2400 baud, 8E1, normal polarity | None known |
| Daikin S21 | 2400 baud, 8E2, normal polarity | Open-source FET level shifters are inverted (`inv_rx=1, inv_tx=1`) |
| Hisense | 9600 baud, 1 stop bit, normal polarity | Some AEH-W4 slots or reversed A/B wiring idle low: inverted recipe |
| Midea | 9600 baud | None documented |
| Panasonic | 9600 baud, even parity | None documented |

---

## 4. Hardware & Memory Constraints

| Constraint | Budget / Value | Rationale |
| :--- | :--- | :--- |
| **Execution context** | Whatever task calls the wrapped IDF function | Wrappers do a few integer comparisons; no allocation, no blocking |
| **Logging** | One `snprintf` into a `char[160]` then `fputs` + `fflush` | Complies with the nano-printf rule in `AGENTS.md` |
| **State** | Counters and one `uint32_t` mask, all `static` | No heap, no NVS, no RTC |
| **Interrupt context** | Unsafe | The wrappers print and must not be called from an ISR |

---

## 5. Public API Specification & Usage

```cpp
// Decision functions (pure, host-testable)
static int  UartSandbox::resolve_target_uart_for_config(int uart, int baud, int parity);
static int  UartSandbox::resolve_target_uart_for_pin(int uart, int tx, int rx);
static int  UartSandbox::resolve_target_uart_for_baud(int uart, uint32_t baud);
static bool UartSandbox::is_uart_driver_delete_permitted(int uart);
static bool UartSandbox::is_gpio_reset_permitted(int gpio);
static bool UartSandbox::is_hvac_pin_assignment_valid(int tx, int rx);

// The whole uart_set_pin wrapper, with the real calls and the verdict injected
static int      UartSandbox::set_pin(const UartPinPorts &io, int uart, int tx, int rx, int rts, int cts);
static uint32_t UartSandbox::get_refused_pin_assignment_count();

// Inversion mask shared with the recipe engine
static void     UartSandbox::set_active_inversion_mask(uint32_t mask);
static uint32_t UartSandbox::get_active_inversion_mask();

// Counters (also available to telemetry)
static uint32_t UartSandbox::get_redirected_param_reconfig_count();
static uint32_t UartSandbox::get_redirected_pin_reconfig_count();
static uint32_t UartSandbox::get_redirected_baud_reconfig_count();
static uint32_t UartSandbox::get_blocked_driver_delete_count();
static uint32_t UartSandbox::get_blocked_gpio_reset_count();
```

Build wiring (`components/openhvac_core/__init__.py`):

```python
cg.add_build_flag("-Wl,--wrap=uart_param_config")
cg.add_build_flag("-Wl,--wrap=uart_set_pin")
cg.add_build_flag("-Wl,--wrap=uart_set_baudrate")
cg.add_build_flag("-Wl,--wrap=uart_set_line_inverse")
cg.add_build_flag("-Wl,--wrap=uart_driver_delete")
cg.add_build_flag("-Wl,--wrap=gpio_reset_pin")
```

A new wrapped symbol needs three edits together: the `--wrap` flag, the `__real_*` extern and the `__wrap_*`
definition, plus a pure decision function and a test.

---

## 6. Known Decoupling Opportunities & Future Improvements

- **Redirect hides upstream bugs.** The sandbox makes a mis-targeting driver work silently. The counters exist so
  this is visible, but they are not yet surfaced in a telemetry slice; adding them to the `bus` slice would let
  Home Assistant flag a brand integration that needs an upstream fix.
- **Layer 1 exists only for CN105.** Other brands rely on Layer 2. That is intended, but the brand YAML should state
  it so a reader does not assume they are unprotected.
- **Pin list.** The console (`1`/`3`) and HVAC (`17` TX / `16` RX) pins now come from the `OPENHVAC_PIN_*` build-info
  macros (board YAML) and are `static_assert`ed to the frozen values, since they are fixed across PCB revisions. The
  protected `2`/`33` entries in the guard lists are still literals.
- **Upstream.** The root-cause report for the CN105 driver lives in
  [`../reference/upstream_cn105_uart0_collision.md`](../reference/upstream_cn105_uart0_collision.md).
