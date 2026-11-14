# OpenHVAC ADC Calibration, Factory Data & User NVS Architecture

**Document Version:** 1.0.0  
**Target Hardware:** OpenHVAC Rev 1.0 (`yaml/board/rev1_0.yaml`)  
**Target MCU:** ESP32-WROOM-32UE (4MB Flash, External U.FL Antenna)  
**Status:** Architecture Reference & Implementation Guide  

---

## 1. Executive Summary

This document establishes the architecture for **ADC power monitoring**, **factory hardware identity**, and **runtime user storage** across the OpenHVAC platform.

Historically, hardware calibration, board identity, and runtime configurations shared overlapping storage patterns. This reference defines the strict separation between:
1. **Silicon Factory ADC Calibration (eFuse)**: Espressif factory-characterized analog curves for precision voltage sampling.
2. **Immutable Factory Hardware Identity (C-Struct)**: Fixed 96-byte signed binary sector at `0x3FF000` (`factory_data`).
3. **Runtime User Storage (User NVS)**: Standard wear-leveled NVS partition at `0x9000` for dynamic UART protocol configurations (`hvac_cfg`), autonomous polarity learning, and Wi-Fi state.

---

## 2. Flash Partition Layout (`yaml/board/partitions.csv`)

The 4MB flash layout is partitioned into distinct functional domains:

```csv
# Name,          Type, SubType, Offset,   Size,     Flags
nvs,             data, nvs,     0x9000,   0x5000,   # 20 KB  - Wear-leveled User NVS (hvac_cfg, WiFi, prefs)
otadata,         data, ota,     0xe000,   0x2000,   # 8 KB   - Active OTA boot slot selection
ota_0,           app,  ota_0,   0x10000,  0x1F0000, # 1984 KB - Primary application slot
ota_1,           app,  ota_1,   0x200000, 0x1F0000, # 1984 KB - Secondary application slot
reserved,        0x40, 0x01,    0x3F0000, 0xF000,   # 60 KB  - Reserved for future crash log / core dumps
factory_data,    0x40, 0x00,    0x3FF000, 0x1000,   readonly # 4 KB - Signed 96B C-Struct factory sector
```

---

## 3. ADC Power Monitoring: Factory eFuse vs. Custom Calibration

### 3.1 Flaws of Custom Self-Calibration
Earlier firmware revisions implemented custom ADC self-calibration (`FactoryCalibration::execute_self_calibration`):
- **Circular Reference Flaw**: The self-calibration sampled the pin and assumed the supply rail was *exactly* 3.300V (or 12.000V) to calculate `cal_divider`. If a DC-DC buck converter output 3.15V due to high load or dropout, the self-calibration scaled 3.15V up to 3.30V, masking actual power brownouts.
- **Redundant Boot Delays**: Holding the BOOT button during early startup to run custom calibration added unnecessary boot window delays and factory jig friction.

### 3.2 Factory Silicon eFuse Calibration Strategy
Every ESP32-WROOM-32UE module contains factory-characterized calibration burned into OTP eFuses at the Espressif factory (Two-Point calibration in `EFUSE_BLK3` or eFuse Vref in `EFUSE_BLK0`).

To achieve absolute millivolt accuracy across both frameworks:

| Framework | Implementation in `openhvac_hal.h` | Calibration Mechanism |
| :--- | :--- | :--- |
| **Arduino** (`USE_ARDUINO`) | `analogReadMilliVolts(pin)` | Arduino-ESP32 HAL queries eFuse Two-Point / Vref curves automatically. |
| **ESP-IDF** (`USE_ESP_IDF`) | `esp_adc/adc_oneshot.h` + `esp_adc/adc_cali.h` | Uses **Line Fitting Scheme** (`adc_cali_create_scheme_line_fitting`), querying silicon eFuse to convert raw counts to calibrated millivolts. |

### 3.3 Voltage Calculation Pipeline
The physical voltage divider (2× 100kΩ resistors for a nominal 2.000× ratio on Rev 1.0) is a hardware constant defined in the board profile and `factory_data`. The rail voltage is computed as:

$$V_{\text{rail}} = \frac{V_{\text{pin\_mv}} \times \text{DividerRatio}}{1000}$$

With 1% tolerance resistors, hardware divider error is under $\pm 1\%$ ($\pm 33\text{ mV}$ on a 3.3V rail), which provides high-precision power health monitoring without requiring any runtime jig calibration.

---

## 4. Factory Hardware Identity: Raw C-Struct (`factory_data`)

Immutable PCBA parameters are stored in the dedicated `factory_data` partition (`0x3FF000`, 4KB, Type `0x40`, SubType `0x00`, `readonly`).

### 4.1 Binary Structure (`OpenHVACFactoryV1Block`)
The factory sector begins with a 96-byte packed C-struct, padded with `0xFF` to the 4096-byte sector boundary:

```
┌────────────────────────────────────────────────────────────────────────┐
│ Header (8 Bytes)                                                       │
│   • uint32_t magic = 0x43415648 ("HVAC")                               │
│   • uint16_t struct_version = 1                                        │
│   • uint16_t payload_len = 32                                          │
├────────────────────────────────────────────────────────────────────────┤
│ Version 1 Body (24 Bytes)                                              │
│   • uint8_t  pcb_major (e.g. 1)                                        │
│   • uint8_t  pcb_minor (e.g. 0)                                        │
│   • uint8_t  hw_variant (0 = Standard Dongle)                          │
│   • uint8_t  mfg_year (e.g. 26 for 2026)                               │
│   • uint8_t  mfg_week (e.g. 46)                                        │
│   • uint8_t  key_id (0 = Root Production Key)                          │
│   • char     sku[2] ("OH")                                             │
│   • uint32_t hw_flags (transceiver, RS485, antenna populated bitmask) │
│   • uint16_t cal_vref_mv (1100 nominal baseline)                       │
│   • uint32_t cal_divider_q16 (Q16.16 fixed-point hardware divider)    │
│   • uint8_t  reserved[6]                                               │
├────────────────────────────────────────────────────────────────────────┤
│ Cryptographic Signature (64 Bytes)                                     │
│   • Ed25519 digital signature over bytes [0 .. 31]                      │
└────────────────────────────────────────────────────────────────────────┘
```

### 4.2 In-Firmware Consumption
- **Class**: `FactoryData` (`components/openhvac_core/factory_data.h`).
- **Read Mechanism**: Directly calls `esp_partition_read()` on the `factory_data` partition.
- **Identity Bridge**: Bridges directly into `SiliconIdentity` for the `BoardResolver` Rainbow Table hardware lookup.

---

## 5. Status of `FactoryNVS` (`factory_nvs.h`)

`FactoryNVS` is **retained for backward-compatible interface stability** but operates primarily as a facade over `FactoryData`:

1. **Read Delegation**: `FactoryNVS::read_identity()`, `read_calibration()`, and `read_auth_signature()` first query `FactoryData`. When valid factory data exists at `0x3FF000`, the methods return immediately.
2. **Legacy NVS Fallback**: The secondary fallback inside `FactoryNVS` attempts to access partition `"factory_cal"`. Because `"factory_cal"` was replaced by `"factory_data"` in `partitions.csv`, these legacy NVS read/write paths (`write_cal_divider()`, `auto_heal()`) are effectively bypassed in production.
3. **No Purge Required**: Leaving `FactoryNVS` in place preserves code cohesion without introducing breaking API changes to calling modules (`board_profile.h`, `openhvac_core.cpp`).

---

## 6. User NVS: Dynamic UART & Protocol Configuration (`hvac_cfg`)

The primary NVS partition (`0x9000`, 20 KB) is managed by standard ESP-IDF NVS drivers and is dedicated to **runtime configuration**.

### 6.1 The `"hvac_cfg"` NVS Namespace
Managed by `HvacConfigManager` (`components/openhvac_core/modules/hvac_config.cpp`), this namespace persists dynamic protocol parameters:

| NVS Key | Type | Description |
| :--- | :--- | :--- |
| **`"driver"`** | `string` | Target protocol driver name (e.g. `"mitsubishi"`, `"hisense"`). |
| **`"baud"`** | `u32` | HVAC bus baud rate (e.g. `9600`, `2400`). |
| **`"parity"`** | `u8` | Parity: `0` (None/8N1), `1` (Even/8E1), `2` (Odd/8O1). |
| **`"stop"`** | `u8` | Stop bits (`1` or `2`). |
| **`"inv_rx"`** | `u8` | Hardware UART RX line inversion (`0` or `1`). |
| **`"inv_tx"`** | `u8` | Hardware UART TX line inversion (`0` or `1`). |
| **`"poll_ms"`** | `u16` | Protocol polling cycle in milliseconds. |
| **`"slug"`** | `string` | Specific AC unit profile slug (e.g. `"msz_gl"`). |
| **`"cfg_crc"`** | `u32` | CRC32 verification checksum. |

### 6.2 Key Runtime Workflows

#### A. Startup Hardware Reconfiguration
During `OpenHVACCore::setup()`, after attaching the physical UART component, the core loads `"hvac_cfg"` from user NVS. If custom settings exist, `HvacConfigManager::apply_uart_hardware()` reconfigures the ESP32 hardware UART registers on the fly.

#### B. Autonomous Bus Polarity Self-Healing
During runtime operation (`OpenHVACCore::loop()`):
1. `BusMonitor` tracks physical UART framing errors.
2. If excessive framing errors occur on an unverified bus, the system detects inverted line signaling (e.g. certain Hisense indoor units).
3. The watchdog dynamically flips hardware line polarity via `HvacConfigManager::apply_inversion(port, true, true)`.
4. It immediately commits `inv_rx = 1` and `inv_tx = 1` into `"hvac_cfg"` in User NVS.
5. On all subsequent reboots, the device boots directly with the correct polarity.

#### C. Home Assistant & Telemetry API Controls
Runtime commands (`set_hvac_baud`, `set_hvac_polarity`, `reconfigure_hvac`, `reset_hvac_config`) update the live hardware registers and synchronize with user NVS.

---

## 7. Storage Architecture Summary Matrix

| Storage Layer | Location | Mutability | Primary Content |
| :--- | :--- | :--- | :--- |
| **Silicon eFuse** | `EFUSE_BLK0` / `BLK3` | One-Time Programmable | Espressif Factory ADC Vref / Two-Point calibration curves, MAC. |
| **Factory Sector** | `0x3FF000` (`factory_data`) | Read-Only Flash | 96B C-Struct: PCB revision, hardware circuit flags, board divider ($2.0\times$), Ed25519 signature. |
| **User NVS** | `0x9000` (`nvs`) | Read/Write (Wear-Leveled) | `"hvac_cfg"` (baud, parity, learned polarity), Wi-Fi credentials, ESPHome state preferences. |
