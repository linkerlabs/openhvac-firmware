# OpenHVAC Firmware Architecture & Specification

This document provides a comprehensive technical overview of the **OpenHVAC** firmware architecture, network interfaces, runtime mechanics, and hardware supervisory subsystems for initial prototype evaluation and developer onboarding.

---

## 1. System Overview & Layered Architecture

OpenHVAC is an industrial-grade, commercial open-source smart HVAC controller platform built on [ESPHome](https://esphome.io) and ESP-IDF for the **ESP32** (ESP32-WROOM-32UE). It provides 100% local, bidirectional serial communication with ductless mini-splits, heat pumps, and multi-split systems.

The firmware architecture enforces strict decoupling between physical hardware, operating services, and HVAC brand drivers:

```
+-------------------------------------------------------------------------+
|                          Application / Control                          |
|         Home Assistant Dashboard / ESPHome Native API / Web UI          |
+-------------------------------------------------------------------------+
                                    |
+-------------------------------------------------------------------------+
|                  Core Supervisor (components/openhvac_core)             |
|   Silicon Resolver | Bus Monitor | Power Rail Watchdog | Flight Logger  |
+-------------------------------------------------------------------------+
                                    |
+-------------------------------------------------------------------------+
|          HVAC Brand Driver (yaml/brands/, yaml/experimental/)           |
|         Mitsubishi CN105 | Daikin S21 | Midea UART | Panasonic          |
+-------------------------------------------------------------------------+
                                    |
+-------------------------------------------------------------------------+
|                   Hardware Profile (yaml/board/)                        |
|        Pinout Mappings | Level Shifters | ADC Dividers | eFuse Table    |
+-------------------------------------------------------------------------+
```

### Composition Model
- **`yaml/board/`**: Hardware pinouts, level shifter logic, ADC divider ratios, and silicon identity.
- **`yaml/services/`**: Core supervisor, mDNS discovery, captive portal, and network telemetry.
- **`yaml/brands/`**: Specific HVAC protocol driver integrations.
- **`toolchain/composer.py`**: Merges these layers at build time into an immutable target configuration without redundant boilerplate.

---

## 2. Networking Architecture & TCP/UDP Ports

OpenHVAC implements a segregated networking model separating consumer control, automated discovery, out-of-band diagnostics, and firmware flashing.

| Protocol | Port | Transport | Purpose & Mechanics |
| :--- | :--- | :--- | :--- |
| **ESPHome Native API** | `6053` | TCP | **Primary Home Assistant Control Plane**. Encrypted with a key that Home Assistant creates and sends to a new unit; unencrypted until then. Handles real-time climate telemetry, sensor states, dynamic configuration services, and commands with sub-second response times. |
| **Diagnostic Sniffer** | `8888` | TCP | **Out-of-Band Bus Telemetry (`openhvac.diag_tcp`)**. ASCII/hex telemetry stream, plain while the unit has no API key and Noise-encrypted once it has one ([`../indepth/diag_encryption_spec.md`](../indepth/diag_encryption_spec.md)); off in Safe Recovery. Used by developers and factory tools (`build.py --sniff`) for non-intrusive live bus packet sniffing, health telemetry, and flight log dumps. Governed by a **10-second inactivity watchdog**. |
| **ESPHome OTA v2** | `3232` | TCP | **Firmware Updates**. Once the unit holds an API key only encrypted uploads are accepted; without a key plain uploads are. Dual-slot A/B OTA updater protocol. Handles block-by-block writes to the standby partition (`ota_0` / `ota_1`) with CRC validation and rollback protection. |
| **Web Server** | `80` | TCP | **Setup hotspot only**. Wi-Fi credential entry and browser-based `.ota.bin` upload (the fallback when Home Assistant or the key is unavailable). Nothing listens on the home network. |
| **Captive Portal DNS** | `53` | UDP | **Wi-Fi Onboarding DNS Redirect**. In SoftAP fallback mode (`OpenHVAC <MAC6> Setup`, e.g. `OpenHVAC 9363A8 Setup`), intercepts DNS requests and resolves all domain queries to the ESP32 AP gateway (`192.168.4.1`). |
| **mDNS Service Discovery** | `5353` | UDP | **Local Network Zero-Config Discovery**. Announces both standard ESPHome records (`_esphomelib._tcp`) and proprietary fleet discovery records (`_linkerlabs._tcp`). |

### LinkerLabs Fleet mDNS Record Structure (`_linkerlabs._tcp`)
The firmware advertises detailed device telemetry in its mDNS TXT records on port 3232:
```text
mac         = "AA:BB:CC:11:22:33"
model       = "openhvac"
brand       = "mitsubishi"
version     = "1.0.0"
hw_rev      = "1.0"
hw_sku      = "OHVAC-REV1-MB"
slot        = "ota_0"
sha         = "a1b2c3d4"
api_port    = "6053"
diag_port   = "8888"
```

---

## 3. Core Platform Mechanics (`components/openhvac_core`)

The `openhvac_core` C++ component runs as an active supervisor (`setup_priority::HARDWARE`) directly on the ESP32.

### 3.1 Hardware Identity & Silicon Provisioning Guard
- **Identity sources:** the board revision and production batch come from the signed `factory_data` partition at `0x3FF000` (the normal production case) or, when present and valid, from the 12-byte eFuse record (`EFUSE_BLK3`), which wins. Revisions are `MAJOR.MINOR` (for example `1.0`). Resolved once by `resolve_board_descriptor()` and owned by `HardwareIdentity`. Every firmware runs on every revision; the profile is chosen at boot. Only a supported board uses the HVAC bus ([which board](../07-hardware-and-factory.md#which-board-may-use-the-bus)).
- **Provisioning guard:** if neither source is valid the core halts startup with a console message and drives no LED pin, so unknown silicon never drives the pins.
- **Factory self-calibration (GPIO0):** holding the BOOT pin during the 500 ms boot window starts a Wi-Fi-off ADC calibration (128 oversampled measurements). The result is currently reported on the console only; it is not stored or applied (see the findings register).
- Details: [`../indepth/hardware_identity_and_provisioning.md`](../indepth/hardware_identity_and_provisioning.md).

### 3.2 Power Rail & RF Inrush Supervisory
- **Active ADC divider monitoring:** samples the 3.3 V buck rail every loop tick via `GPIO33` (ADC1_CH5) and classifies it as nominal, undervoltage, overvoltage, unpowered or sensor-floating.
- **RF dip analysis:** captures a cold-boot voltage before Wi-Fi starts and a post-RF sample right after association; the largest dip below the cold baseline is latched (`rf_sag_warning` above 250 mV).
- **Brownout and reset tracking:** reset reasons and brownout/boot counters live in RTC fast RAM (`RTC_NOINIT`), so they survive soft resets but not power loss.
- Details: [`../indepth/power_monitoring.md`](../indepth/power_monitoring.md).

### 3.3 UART Bus Monitor & Health Watchdogs
- **Hardware error counters:** framing, parity, break and FIFO-overflow flags are read from the ESP32 UART peripheral and exposed in telemetry.
- **Bus state machine:** `BOOT_GRACE` (30 s) then `SYNCED_ACTIVE`, or a fault state: `CABLE_DISCONNECTED` (no activity for 5 s, or three unanswered polls), `POLARITY_INVERTED`, `NOISY_OR_BAUD_FAULT`, `PARITY_ERROR`. Faults are debounced for 1 s. The state is published in the `bus` and `live` telemetry slices and as `bus_status_changed` events (one per verdict or AC link change).
- **Polarity is never changed automatically.** Inversion comes from the brand default or a recipe pushed by Home Assistant.
- Details: [`../indepth/hvac_bus_monitor_and_recipes.md`](../indepth/hvac_bus_monitor_and_recipes.md), [`../indepth/uart_sandbox.md`](../indepth/uart_sandbox.md).

### 3.4 Boot Log Capture & Diagnostic Stream
- **Boot capture:** an 8 KB statically allocated buffer records log lines and bus frames until its memory limit (8 KB) or its time limit (120 s after boot), whichever comes first, then freezes.
- **Diagnostic stream (TCP 8888, encrypted on a keyed unit):** on connect the client receives the boot banner, the replayed boot capture (paced, never blocking the loop), any frames held during the replay, then live frames and logs. A 10 s inactivity watchdog closes idle sessions.
- Details: [`../indepth/telemetry_and_diagnostics.md`](../indepth/telemetry_and_diagnostics.md).

### 3.5 Runtime Dynamic HVAC Reconfiguration
Home Assistant can apply a model-specific **recipe** on top of the brand's compiled UART profile without recompiling firmware:
- Services: `apply_hvac_recipe`, `reset_hvac_config`.
- Currently supported override: RX/TX line inversion (baud/parity/stop-bit overrides are rejected until `UART_FORMAT` lands). The compiled brand profile is the immutable base.
- Saved atomically as one 32-byte override record in user NVS (`hvac_cfg`/`recipe`). Details: [`../indepth/storage_and_partitions.md`](../indepth/storage_and_partitions.md).

---

## 4. Hardware Interfaces & Physical Layer Mechanics

The default commercial reference hardware (Rev 1.0) isolates the ESP32 from high-voltage transients on the HVAC control board:

```
+------------------+         +----------------------+         +--------------------+
|  HVAC Unit Port  |         | Level shifting       |         |    ESP32 SoC       |
|  (CN105 / S21)   | <=====> | 5V <------------ 3.3V | <=====> | RX2 (GPIO16)       |
|  5V / 12V Rail   |         | Non-inverting        |         | TX2 (GPIO17)       |
+------------------+         +----------------------+         +--------------------+
         |                                                               |
         +-----> Buck Converter (5V -> 3.3V) ----> Rail Monitor <--------+ (GPIO33 / ADC1)
```

| Signal | ESP32 Pin | Function | Notes |
| :--- | :--- | :--- | :--- |
| **HVAC UART RX** | `GPIO16` | Serial input from AC | Level-shifted (5V $\rightarrow$ 3.3V), not inverted. |
| **HVAC UART TX** | `GPIO17` | Serial output to AC | Two 2N7002 stages with a 3.3 V pull-up (not driven to 5 V), not inverted. |
| **Status LED** | `GPIO2` | Visual indicator | Rev 1.0 pin, from the board table. Strapping pin. Flashes 500 ms on, 500 ms off while waiting for Wi-Fi (also in the setup hotspot); a 40 ms strobe every 3 s when connected and healthy. All patterns: [troubleshooting](../guides/troubleshooting.md#what-the-status-led-means). |
| **Rail Monitor** | `GPIO33` | 3.3V Buck ADC | ADC1_CH5 via $2 \times 100\,\text{k}\Omega$ voltage divider (`multiply: 2.0`). |
| **Diag Console** | `GPIO1` / `GPIO3` | UART0 flashing & logs | Factory tooling and development logging (115200 baud). |

---

## 5. Toolchain, Build Pipeline & Dual-Slot Partitions

### 5.1 Zero-Dependency Python Toolchain
All build and release utilities (`build.py`, `toolchain/composer.py`) depend strictly on the **Python standard library**. No virtual environment or external `pip` packages are required.

### 5.2 Deterministic Caching
- Builds execute in a containerized environment using `ghcr.io/esphome/esphome:stable` backed by a Docker cache volume (`openhvac_cache:/cache`).
- Avoids dynamic timestamps in generated YAML files to prevent CMake/Ninja cache invalidations; build timestamps are resolved at compile time via C++ preprocessor macros (`__DATE__ " " __TIME__`).

### 5.3 Partition Table (`yaml/board/partitions.csv`)
The 4 MB flash uses two symmetric 1,984 KB application slots:
- `nvs` (`0x9000`, 20 KB): ESPHome preferences and the HVAC recipe record.
- `otadata` (`0xE000`, 8 KB): active OTA slot and image state.
- `ota_0` (`0x10000`, 1,984 KB) and `ota_1` (`0x200000`, 1,984 KB): application slots.
- `reserved` (`0x3F0000`, 60 KB): unused.
- `factory_data` (`0x3FF000`, 4 KB, read-only): hardware identity block written once at the factory.

See [`../indepth/storage_and_partitions.md`](../indepth/storage_and_partitions.md).

---

## 6. Developer & Diagnostic Workflows

### Live Diagnostic Sniffing (TCP Port 8888)
Connect to the device's diagnostic server using `build.py` or a raw socket:
```bash
# Unit without an API key
python build.py --sniff <device-ip>

# Keyed unit: needs `python -m pip install aioesphomeapi`, and the API key in the environment variable
# OPENHVAC_NOISE_PSK (or name another with --key-env NAME); --plain ignores a set key
python build.py --sniff <device-ip>

# Or via netcat / telnet (units without a key only)
nc <device-ip> 8888
```
This prints the real-time boot banner, rail voltages, RSSI, and raw serial hex packets exchanged with the HVAC indoor unit.

### Configuration Syntax Validation
```bash
python build.py --brand mitsubishi -a config
```

### Local Compilation & Device Flashing
```bash
# Compile and output factory/ota binaries into diy/mitsubishi/
python build.py --brand mitsubishi

# Compile and flash a dev board over its USB socket. The OpenHVAC board has no USB: see docs/guides/flashing.md
python build.py --brand mitsubishi -a run
```
