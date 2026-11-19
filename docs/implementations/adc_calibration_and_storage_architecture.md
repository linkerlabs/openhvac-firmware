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
│   • uint8_t  reserved[12] (Reserved for future hardware expansion)     │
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

## 5. Purge of `FactoryNVS` (`factory_nvs.h`)

`FactoryNVS` has been **completely purged** from the codebase:

1. **Direct `FactoryData` Adoption**: All hardware identity lookups in `board_profile.h` and calibration queries in `openhvac_core.cpp` interface directly with the high-performance C-struct `FactoryData` sector at `0x3FF000`.
2. **Elimination of Dead Partition Logic**: Because the `"factory_cal"` partition is no longer present in `partitions.csv`, the 250+ lines of unused partition mounting, key fetching, and fallback code in `factory_nvs.h` were eliminated.
3. **Clean Decoupling**: Removing `factory_nvs.h` completely severs factory hardware data from NVS, ensuring that user NVS (`0x9000`) is exclusively reserved for runtime dynamic configurations (`hvac_cfg`, Wi-Fi, and ESPHome preferences).

---

## 6. User NVS: Atomic Dongle Recipe & Protocol Configuration (`"hvac_cfg"`)

The primary NVS partition (`0x9000`, 20 KB) is managed by standard ESP-IDF wear-leveled NVS drivers and is dedicated to **runtime configuration**.

### 6.1 The 32-Byte Atomic Recipe Blob (`KEY_RECIPE = "recipe"`)
Managed by `HvacConfigManager` (`components/openhvac_core/modules/hvac_config.h/.cpp`), the legacy 9 individual NVS keys (`driver`, `baud`, `parity`, `stop`, `inv_rx`, `inv_tx`, `poll_ms`, `slug`, `cfg_crc`) have been consolidated into a **single 32-byte atomic blob** stored under the key `"recipe"`.

This struct occupies **exactly one 32-byte NVS entry slot**, eliminating flash write fragmentation, wear overhead, and partial-write corruption during unexpected power loss:

```cpp
struct __attribute__((packed)) HvacRecipeRecord {
  uint8_t  magic;                              // 0x52 ('R' for Recipe, 1 byte)
  uint8_t  recipe_ver;                         // Recipe schema version (1 byte)
  uint16_t poll_ms;                            // Polling interval in ms (2 bytes)
  uint32_t baud;                               // Physical UART baud rate (4 bytes)
  uint32_t flags;                              // 32-bit aggregate bitfield (4 bytes)
  char     recipe[MAX_RECIPE_NAME_LEN];        // Capped dongle variant recipe name (20 bytes)
};
static_assert(sizeof(HvacRecipeRecord) == 32, "HvacRecipeRecord must be exactly 32 bytes for 1 NVS slot");
```

#### 32-Bit Aggregate Protocol & Hardware Flags (`flags`)
| Bit Offset | Name | Mask | Description |
| :--- | :--- | :--- | :--- |
| **`[0]`** | `inv_rx` | `0x00000001` | UART RX signal polarity (`0` = Normal, `1` = Inverted). |
| **`[1]`** | `inv_tx` | `0x00000002` | UART TX signal polarity (`0` = Normal, `1` = Inverted). |
| **`[2..3]`** | `parity` | `0x0000000C` | Parity mode (`0` = None/8N1, `1` = Even/8E1, `2` = Odd/8O1). |
| **`[4]`** | `stop_bits` | `0x00000010` | Stop bits (`0` = 1 Stop Bit, `1` = 2 Stop Bits). |
| **`[5..31]`** | `reserved` | `0xFFFFFFE0` | Reserved for future transceiver modes (RS-485 DE pin, hardware flow control). |

#### Capped Dongle Variant Recipe Name (`recipe`)
- **Capacity**: Strictly capped to `MAX_RECIPE_NAME_LEN = 20` bytes (19 ASCII characters + null terminator).
- **Purpose**: Unifies brand and dongle profile variant (e.g. `"mitsubishi"`, `"hisense"`, `"daikin_s21"`, `"midea_dongle_v2"`).
- **Safety**: `set_recipe_name()` truncates oversized input automatically, guaranteeing zero buffer overflows.

### 6.2 Key Runtime Workflows

#### A. Startup Hardware Reconfiguration
During `OpenHVACCore::setup()`, after attaching the physical UART component, the core loads `"recipe"` from user NVS. If a valid record exists (`magic == 0x52`), `HvacConfigManager::apply_uart_hardware()` unpacks the bitfield flags and reconfigures the ESP32 hardware UART registers on the fly.

#### B. Dynamic Protocol Configuration & Polarity Management
During runtime operation:
1. `BusMonitor` tracks physical UART framing, parity, and break errors without guessing.
2. Inverted line signaling (e.g. certain Hisense indoor units) is managed deterministically via protocol recipes.
3. When an inverted recipe is activated via Home Assistant or API (`set_hvac_polarity` or `set_hvac_recipe`), `HvacConfigManager::apply_inversion(port, inv_rx, inv_tx)` applies the configuration to hardware registers and registers it with `UartSandbox`.
4. It commits the configuration atomically into `"recipe"` in User NVS.
5. On all subsequent reboots, the device boots directly with the verified recipe parameters.

#### C. Home Assistant & Telemetry API Controls
Runtime commands (`set_hvac_recipe`, `set_hvac_config`, `set_hvac_baud`, `set_hvac_polarity`, `reset_hvac_config`) update the live hardware registers and synchronize with user NVS via single atomic writes.

---

## 7. Storage Architecture Summary Matrix

| Storage Layer | Location | Mutability | Primary Content |
| :--- | :--- | :--- | :--- |
| **Silicon eFuse** | `EFUSE_BLK0` / `BLK3` | One-Time Programmable | Espressif Factory ADC Vref / Two-Point calibration curves, MAC. |
| **Factory Sector** | `0x3FF000` (`factory_data`) | Read-Only Flash | 96B C-Struct: PCB revision, hardware circuit flags, board divider ($2.0\times$), Ed25519 signature. |
| **User NVS** | `0x9000` (`nvs`) | Read/Write (Wear-Leveled) | `"hvac_cfg"` (baud, parity, learned polarity), Wi-Fi credentials, ESPHome state preferences. |
