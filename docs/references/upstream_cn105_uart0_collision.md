# Upstream Analysis & PR Proposal: MitsubishiCN105ESPHome UART0 Collision

> **Target Repository**: [echavet/MitsubishiCN105ESPHome](https://github.com/echavet/MitsubishiCN105ESPHome)  
> **Affected Files**: `components/cn105/climate.py` (lines 281–295), `components/cn105/cn105.cpp` (lines 419–425)  
> **Status**: Reference document (upstream submission draft)  

---

## 1. Executive Summary

During cold-boot and packet timeout testing on ESP32 boards using standard HVAC UART pins (e.g., `GPIO16`/`GPIO17`) alongside the default ESPHome serial logger on `UART0` (115200 baud), a severe edge case was identified in `echavet/MitsubishiCN105ESPHome`:
* When the AC unit fails to acknowledge the initial connection handshake (`checkFirstConnection`), `force_low_level_uart_reinit()` triggers.
* The function inadvertently targets **`UART_NUM_0`** (the hardware debug console), reclocking it to 2400 baud 8E1 and remapping pins.
* This immediately destroys the serial console, corrupts UART logs into framing noise, and causes watchdog timeouts that trigger dual-OTA rollbacks.

This document performs an objective devil's advocate analysis from the upstream maintainers' viewpoint, explains why the bug exists, and provides a polished, respectful GitHub issue and PR draft.

---

## 2. Devil's Advocate: Maintaining Upstream Empathy vs. Platform Bias

Before proposing changes to an open-source project with 1,200+ stars, we must critically evaluate their perspective to ensure we are not imposing platform-specific biases.

### The Upstream Maintainer's Perspective (`@echavet`)
1. **Why `force_low_level_uart_reinit()` Was Created**:
   - Mitsubishi CN105 protocol uses 2400 baud, 8 data bits, Even parity, 1 stop bit (`8E1`).
   - Many heat pumps fail to respond if the line capacitance or startup transients skew the initial byte.
   - High-level ESPHome `UARTComponent` does not expose low-level hardware FIFO purges, clock source fixes (`UART_SCLK_XTAL`), or runtime pull-up resets.
   - The low-level reinitialization function was an effective rescue mechanism for cold-boot lockups.

2. **Why `UART_NUM_0` Was Targeted**:
   - A substantial portion of the community uses **M5Stack Atom S3**, **Atom Lite**, or minimal ESP8266 dongles.
   - In `examples/m5stack-atoms3/atom-m5.yaml`, pins are `GPIO1` (TX) and `GPIO2` (RX), with the logger redirected to `USB_CDC` (USB native serial, not UART0).
   - In **Issue #725**, upstream explicitly documented:
     > *"If you use UART0 for CN105, you must move the logger to USB_CDC or UART1."*
   - For users on those micro-dongles, reinitializing `UART_NUM_0` is **completely intentional and functional**.

### Where Our Initial Platform Bias Was
* If we submitted a naive PR that simply asserted: *"Never touch `UART_NUM_0` on ESP32!"*, we would **break the Atom S3 and ESP8266 user base**.
* The maintainer would rightly reject such a proposal because for minimal dongles without level shifters, `UART0` is the only exposed serial port.

### The Real Objective Flaw
The flaw is **not** that `UART_NUM_0` is supported.  
The flaw is that **`get_uart_port_index()` assumes the YAML list index in `core_config["uart"]` corresponds 1:1 to hardware peripheral `uart_port_t`**:
* In ESPHome, `uart:` is simply a YAML list.
* If a standard board defines **one** `uart:` block for CN105 on GPIO 16/17, its index in the YAML list is `0`.
* The Python generator maps `index 0` $\to$ `UART_NUM_0`, ignoring the fact that `logger:` is actively using `UART_NUM_0` on GPIO 1/3 at 115200 baud!

---

## 3. Forensic Code Anatomy

### A. The Python Assumption (`components/cn105/climate.py`)
```python
def get_uart_port_index(core_config, target_uart_id_str):
    # ESPHome ne fournit pas directement l'index de contrôleur; on l'infère
    # via l'ordre de déclaration ou restons à 0 par défaut.
    # On tente d'associer l'objet id() à sa position.
    idx = 0
    for i, uart_conf_item in enumerate(core_config.get("uart", [])):
        if str(uart_conf_item[CONF_ID]) == target_uart_id_str:
            idx = i  # souvent 0 => UART0, 1 => UART1, 2 => UART2
            break
    if idx < 0:
        idx = 0
    if idx > 2:
        idx = 2
    return idx
```
* As the French inline comment acknowledges (`souvent 0 => UART0...`), this is an inference heuristic.
* On standard ESP32 boards with a single `uart:` bus for HVAC, `i == 0`, yielding `idx = 0`.

### B. The C++ Sledgehammer (`components/cn105/cn105.cpp`)
```cpp
void CN105Climate::force_low_level_uart_reinit() {
#ifdef USE_ESP32
    // We use the port passed by set_uart_port (fallback UART0 if unknown)
    const uart_port_t port = (this->uart_port_ == 1) ? UART_NUM_1 :
#ifdef UART_NUM_2
    (this->uart_port_ == 2) ? UART_NUM_2 :
#endif
        UART_NUM_0;

    // Overwrites baud rate, parity, and steals pins onto UART_NUM_0
    uart_param_config(port, &cfg);
    uart_set_pin(port, (gpio_num_t)tx, (gpio_num_t)rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    uart_set_baudrate(port, cfg.baud_rate);
```

### C. The Failure Cascade
```
[AC Timeout (checkFirstConnection)]
             │
             ▼
[force_low_level_uart_reinit() called]
             │
             ▼
[get_uart_port_index() returned 0] ──> Targets UART_NUM_0
             │
             ▼
[UART0 Reclocked to 2400 8E1] ──> GPIO 1/3 Console Muted / Corrupted
             │
             ▼
[ESPHome Log Flush / FreeRTOS Crash] ──> Watchdog Triggered
             │
             ▼
[Dual-OTA Bootloop Threshold Exceeded] ──> Unintended Rollback
```

---

## 4. Proposed Upstream Engineering Solutions

A high-quality solution must accommodate **both** setups:
1. **Atom S3 / Dongles**: CN105 on GPIO 1/2 or 1/3, Logger on `USB_CDC` or disabled $\to$ `UART_NUM_0` is valid.
2. **Standard ESP32 / OpenHVAC**: CN105 on GPIO 16/17 (or other user pins), Logger on `UART0` (115200) $\to$ Must target `UART_NUM_1` or `UART_NUM_2`.

### Option 1: Smart Logger-Aware Port Inference in `climate.py` (Recommended)
Check if `logger` is actively configured for `UART0`. If logger is using `UART0` and the user's pins are not GPIO 1 & 3, offset the inferred index:

```python
def get_uart_port_index(core_config, target_uart_id_str):
    idx = 0
    for i, uart_conf_item in enumerate(core_config.get("uart", [])):
        if str(uart_conf_item[CONF_ID]) == target_uart_id_str:
            idx = i
            break

    # Guard: Check if logger owns UART0
    logger_conf = core_config.get("logger", {})
    logger_hw = logger_conf.get("hardware_uart", "UART0")
    logger_baud = logger_conf.get("baud_rate", 115200)

    # If logger is active on UART0 and this is the first user UART, shift to UART1/2
    if logger_hw == "UART0" and logger_baud > 0 and idx == 0:
        # User defined a single UART, but UART0 is busy with console logs
        idx = 1

    return min(max(idx, 0), 2)
```

### Option 2: Add Explicit `uart_port` in Schema
Allow users to explicitly declare the hardware port if auto-inference is ambiguous:
```yaml
climate:
  - platform: cn105
    uart_id: hvac_uart
    uart_port: 2   # Explicitly binds to UART_NUM_2
```

### Option 3: C++ Console Protection Guard in `cn105.cpp`
If the port resolves to `UART_NUM_0`, but the configured pins are not the default console pins (1 and 3), prevent stealing the console:
```cpp
#ifdef USE_ESP32
    if (port == UART_NUM_0 && (this->tx_pin_ != 1 && this->rx_pin_ != 3)) {
        // Fallback to secondary port on classic ESP32
#ifdef UART_NUM_2
        port = UART_NUM_2;
#else
        port = UART_NUM_1;
#endif
        ESP_LOGW(TAG, "UART0 is reserved for serial console; redirected reinit to port %d", (int)port);
    }
#endif
```

---

## 5. Ready-to-Post GitHub Issue Draft

```markdown
**Title:** fix(uart): force_low_level_uart_reinit targets UART0 on ESP32 when logger is active (causing console corruption & bootloops)

Hi @echavet and contributors,

First off, thank you so much for maintaining this project! It is by far the standard and most reliable way to integrate Mitsubishi heat pumps into ESPHome, and `force_low_level_uart_reinit()` has solved cold-boot connection issues for many users.

While performing connection recovery testing on an ESP32 board using standard hardware pins (GPIO 16/17) with the default serial logger on UART0, we discovered a subtle edge case that causes serial corruption and crash loops.

### The Behavior
When the heat pump is disconnected or fails the initial connection timeout (`checkFirstConnection`), `force_low_level_uart_reinit()` is called. Immediately after, the serial log console (at 115200 baud) becomes corrupted with framing errors and break characters, and the ESP32 can enter a crash/bootloop.

### Root Cause
In `components/cn105/climate.py` (lines 281–295), `get_uart_port_index()` infers the ESP32 hardware UART port number from the YAML list index:

```python
for i, uart_conf_item in enumerate(core_config.get("uart", [])):
    if str(uart_conf_item[CONF_ID]) == target_uart_id_str:
        idx = i  # souvent 0 => UART0, 1 => UART1, 2 => UART2
        break
```

1. On devices like the **M5Stack Atom S3** (where `logger:` is redirected to `USB_CDC` and CN105 is wired to GPIO 1/2), index `0` mapping to `UART_NUM_0` works as intended.
2. However, on standard ESP32 boards where:
   - `logger:` is active on `UART_NUM_0` (GPIO 1/3, 115200 baud, default).
   - `uart:` has a single entry for CN105 on other pins (e.g. GPIO 16/17).

Because there is only one `uart:` block in YAML, `i == 0`. The Python code sets `uart_port_ = 0`. In `cn105.cpp`:

```cpp
const uart_port_t port = (this->uart_port_ == 1) ? UART_NUM_1 :
#ifdef UART_NUM_2
    (this->uart_port_ == 2) ? UART_NUM_2 :
#endif
        UART_NUM_0;
```

`force_low_level_uart_reinit()` executes `uart_param_config(UART_NUM_0, &cfg)` and `uart_set_pin(...)`, reconfiguring the console UART from 115200 to 2400 baud and assigning pins 16/17 to it. The serial console is destroyed, and subsequent `ESP_LOG` flushes trigger kernel panics.

### Proposed Solutions (Preserving Atom S3 Compatibility)
We want to keep the Atom S3 / GPIO 1/2 use case fully working while protecting standard ESP32 boards:

* **Approach A (Logger-aware inference in `climate.py`)**: If `logger` is enabled with `hardware_uart: UART0` (or baud > 0) and the user's pins are not GPIO 1 & 3, map index 0 to `UART_NUM_1` (or `UART_NUM_2`).
* **Approach B (Optional YAML override)**: Allow an optional `uart_port: 1` or `uart_port: 2` under `climate.cn105` in YAML.
* **Approach C (C++ Pin Safety Check)**: In `cn105.cpp`, if `port == UART_NUM_0`, verify whether `tx_pin == 1` and `rx_pin == 3`. If not, redirect to `UART_NUM_1` or `UART_NUM_2`.

We would be happy to submit a clean PR implementing whichever approach best aligns with your project's architectural guidelines!
```

---

## 6. Local Platform Guardrail Status

OpenHVAC does not depend on the upstream fix. Two layers protect every brand build:

1. **Brand hook (CN105 only):** `yaml/brands/mitsubishi.yaml` calls `set_uart_port(1)` at boot priority 800, before the
   driver's `setup()`, so the driver never infers port 0.
2. **Linker sandbox (all brands):** six wrapped calls (`uart_param_config`, `uart_set_pin`, `uart_set_baudrate`,
   `uart_set_line_inverse`, `uart_driver_delete`, `gpio_reset_pin`) **redirect** rogue UART0 reconfiguration to the HVAC UART
   instead of failing, block deletion of the console driver, protect system pins and preserve the active polarity.

Details and the full behavior table: [`../indepth/uart_sandbox.md`](../indepth/uart_sandbox.md).

> *Status of this document:* reference material for an upstream issue/PR. It is not part of the firmware specification.
