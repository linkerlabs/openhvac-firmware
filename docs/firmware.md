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
|                   HVAC Brand Driver (yaml/brands/)                      |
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
| **ESPHome Native API** | `6053` | TCP | **Primary Home Assistant Control Plane**. Encrypted/authenticated binary stream. Handles real-time climate telemetry, sensor states, dynamic configuration services, and commands with sub-second response times. |
| **Diagnostic Sniffer** | `8888` | TCP | **Out-of-Band Bus Telemetry (`openhvac.diag_tcp`)**. Raw ASCII/hex telemetry socket. Used by developers and factory tools (`build_production.py --sniff`) for non-intrusive live bus packet sniffing, health telemetry, and flight log dumps. Governed by a **10-second inactivity watchdog**. |
| **ESPHome OTA v2** | `3232` | TCP | **Authenticated Firmware Updates**. Dual-slot A/B OTA updater protocol. Handles block-by-block writes to the standby partition (`ota_0` / `ota_1`) with CRC validation and rollback protection. |
| **Web Server** | `80` | TCP | **Embedded HTTP Engine & Provisioning UI**. Serves the local web interface for standalone diagnostics, manual Wi-Fi credential entry, and browser-based `.ota.bin` uploads. |
| **Captive Portal DNS** | `53` | UDP | **Wi-Fi Onboarding DNS Redirect**. In SoftAP fallback mode (`<Brand> Setup`), intercepts DNS requests and resolves all domain queries to the ESP32 AP gateway (`192.168.4.1`). |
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
- **Immutable Silicon Identity**: Physical board revision and production batches are derived from ESP32 eFuse blocks (BLOCK3) and read via `BoardResolver`. Hardware revisions follow a strict 2-byte format (`MAJOR.MINOR`, e.g., `1.0`).
- **Provisioning Guard**: If firmware is booted on unprovisioned silicon missing valid eFuse signatures, the core halts startup immediately to protect the board from incorrect pin states or unverified voltages.
- **Factory Calibration (GPIO0)**: Holding the strapping pin during the boot window triggers high-accuracy ADC rail calibration (128 oversampled measurements) without enabling the Wi-Fi radio, persisting the calibration divider into non-volatile storage (`factory_nvs`).

### 3.2 Power Rail & RF Inrush Supervisory
- **Active ADC Divider Monitoring**: Samples the 3.3V buck regulator rail continuously via `GPIO33` (ADC1_CH5).
- **RF Dip Analysis**: Captures a "cold" voltage snapshot before the Wi-Fi radio starts, followed by a "post-RF" measurement immediately after Wi-Fi association. The peak drop (`v_max_dip_mv`) is logged to detect weak AC mainboard 5V auxiliary lines.
- **Brownout & Reset Tracking**: Retains reset reason flags and brownout counters across reboots using RTC fast memory and NVS.

### 3.3 UART Bus Monitor & Health Watchdogs
- **Physical Bus Error Counters**: Tracks hardware UART framing errors, parity errors, and FIFO overflows directly from the ESP32 hardware peripheral registers.
- **Cable Disconnect Alarm**: If no valid bytes are received on the serial bus for longer than **20 seconds** (`BUS_SILENT_THRESHOLD_MS`), the `Bus Cable Disconnected` binary sensor raises a fault entity in Home Assistant.
- **Polarity Inversion Grace**: Accommodates transceiver stabilization during boot (10s grace period) before assessing signal polarity validity.

### 3.4 Dual-Zone Static SRAM Flight Logger
- To eliminate heap fragmentation during prolonged operation, diagnostic logs and bus traces are captured in a statically allocated circular buffer in internal SRAM.
- The buffer holds pre-boot diagnostics, hardware initialization events, and the most recent bus transactions, ready to be dumped over TCP port 8888 on connection.

### 3.5 Runtime Dynamic HVAC Reconfiguration
Through the Home Assistant API service `set_hvac_config`, administrators can adjust UART communication parameters at runtime without recompiling firmware:
- Configurable parameters: Driver, Baud Rate, Parity, Stop Bits, RX/TX Inversion, and Polling Interval.
- Validated with CRC checksums and saved to user NVS (`hvac_cfg`).

---

## 4. Hardware Interfaces & Physical Layer Mechanics

The default commercial reference hardware (`rev1_0`) isolates the ESP32 from high-voltage transients on the HVAC control board:

```
+------------------+         +----------------------+         +--------------------+
|  HVAC Unit Port  |         | Bidirectional Shifter|         |    ESP32 SoC       |
|  (CN105 / S21)   | <=====> | 5V <------------ 3.3V | <=====> | RX2 (GPIO16)       |
|  5V / 12V Rail   |         | Normal Biased        |         | TX2 (GPIO17)       |
+------------------+         +----------------------+         +--------------------+
         |                                                               |
         +-----> Buck Converter (5V -> 3.3V) ----> Rail Monitor <--------+ (GPIO33 / ADC1)
```

| Signal | ESP32 Pin | Function | Notes |
| :--- | :--- | :--- | :--- |
| **HVAC UART RX** | `GPIO16` | Serial input from AC | Bi-directional level-shifted (5V $\rightarrow$ 3.3V). |
| **HVAC UART TX** | `GPIO17` | Serial output to AC | Bi-directional level-shifted (3.3V $\rightarrow$ 5V). |
| **Status LED** | `GPIO2` | Visual indicator | Strapping pin. Rapid blink on AP boot; solid when connected. |
| **Rail Monitor** | `GPIO33` | 3.3V Buck ADC | ADC1_CH5 via $2 \times 100\,\text{k}\Omega$ voltage divider (`multiply: 2.0`). |
| **Diag Console** | `GPIO1` / `GPIO3` | UART0 flashing & logs | Direct factory jig & development logging interface (115200 baud). |

---

## 5. Toolchain, Build Pipeline & Dual-Slot Partitions

### 5.1 Zero-Dependency Python Toolchain
All build and release utilities (`build.py`, `toolchain/composer.py`, `production/build_production.py`) depend strictly on the **Python standard library**. No virtual environment or external `pip` packages are required.

### 5.2 Deterministic Caching
- Builds execute in a containerized environment using `ghcr.io/esphome/esphome:stable` backed by a Docker cache volume (`openhvac_cache:/cache`).
- Avoids dynamic timestamps in generated YAML files to prevent CMake/Ninja cache invalidations; build timestamps are resolved at compile time via C++ preprocessor macros (`__DATE__ " " __TIME__`).

### 5.3 Partition Table (`yaml/board/partitions.csv`)
The 4MB flash layout uses symmetric 1.8MB application partitions:
- `nvs` (`0x9000`, 16 KB): User configuration and Wi-Fi credentials.
- `otadata` (`0xd000`, 8 KB): Active OTA partition selection state.
- `factory_nvs` (`0xf000`, 16 KB): Factory calibration factors, board revision, and LinkerLabs auth keys.
- `ota_0` (`0x10000`, 1856 KB): Primary firmware application slot.
- `ota_1` (`0x1E0000`, 1856 KB): Secondary firmware application slot for seamless background updates.

---

## 6. Developer & Diagnostic Workflows

### Live Diagnostic Sniffing (TCP Port 8888)
Connect to the device's diagnostic server using the production CLI or raw socket:
```bash
# Using LinkerLabs production diagnostic tool
python production/build_production.py --sniff 192.168.1.150

# Or via netcat / telnet
nc 192.168.1.150 8888
```
This prints the real-time boot banner, rail voltages, RSSI, and raw serial hex packets exchanged with the HVAC indoor unit.

### Configuration Syntax Validation
```bash
python build.py --brand mitsubishi -a config
```

### Local Compilation & Device Flashing
```bash
# Compile and output factory/ota binaries into dist/mitsubishi/
python build.py --brand mitsubishi

# Compile and flash directly to connected hardware via USB
python build.py --brand mitsubishi -a run
```
