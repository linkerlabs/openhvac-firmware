# OpenHVAC Hardware Specification

This document details the physical hardware design, pin assignments, electrical constraints, and peripheral interfaces for the **OpenHVAC Controller** platform.

---

## Hardware Revision 1.0 (`rev1_0`)

The standard production hardware profile is based on the **ESP32-WROOM-32UE** module.

```text
               +--------------------------------------+
               |       ESP32-WROOM-32UE Module        |
               |                                      |
               |  [U.FL/IPEX External Antenna Port]   |
               +--------------------------------------+
                                  |
    +-----------------------------+-----------------------------+
    |                             |                             |
    v                             v                             v
[HVAC Comm Bus]           [Power & Monitoring]         [Diag & Service]
- GPIO16 (RX2)            - GPIO33 (Buck Rail ADC)     - GPIO1 (TX0)
- GPIO17 (TX2)            - Step-down 3.3V Buck        - GPIO3 (RX0)
- Bidirectional Level       Regulator (2x 100k         - 115200 Baud Console
  Shifting (3.3V <-> 5V)    divider + 0.1µF cap)       - Factory Jig Header
                                                       - GPIO2 (Status LED)
```

### Module Specifications

* **Microcontroller**: Espressif ESP32-D0WD-V3 (Dual-Core Tensilica LX6 @ 240MHz).
* **Flash Memory**: 4MB SPI Flash.
* **RF Architecture**: External IPEX/U.FL antenna connector.  
  * *Design Rationale*: Internal PCB trace antennas suffer severe RF attenuation when placed inside metal HVAC chassis, wall recesses, or dense plastic shrouds. The external antenna ensures reliable long-range connection to your 2.4 GHz home automation network.
* **Power Supply Input**: Directly sourced from the indoor HVAC unit bus (5V or 12V depending on brand) stepped down via onboard high-efficiency switching buck regulator to 3.3V.

---

## Pinout & Signal Mapping

| Signal Name | ESP32 Pin | Function | Electrical Characteristics & Notes |
| :--- | :--- | :--- | :--- |
| **HVAC_RX** | `GPIO16` (U2RXD) | HVAC Serial Receive | Connected to HVAC TX line via bidirectional level shifter. Normal-biased. |
| **HVAC_TX** | `GPIO17` (U2TXD) | HVAC Serial Transmit | Connected to HVAC RX line via bidirectional level shifter. Normal-biased. |
| **BUCK_ADC**| `GPIO33` (ADC1_CH5) | 3.3V Rail Voltage Monitor | Sensed through a 2× 100kΩ divider with a 0.1µF ceramic filter capacitor (`multiplier: 2.0`). |
| **STATUS_LED**| `GPIO2` | Activity Indicator | Onboard LED. Active HIGH. Note: Strapping pin; kept floating/unloaded during power-on boot. |
| **DIAG_TX** | `GPIO1` (TX0) | Debug Console Transmit | 115200 baud serial log output and factory flash programming. |
| **DIAG_RX** | `GPIO3` (RX0) | Debug Console Receive | Programming interface and factory jig handshake. |

---

## Subsystem Details

### 1. HVAC Level Shifter Interface
Different HVAC manufacturers use varying logic levels on their expansion headers (e.g., 5V TTL on Mitsubishi CN105, Daikin S21, and Panasonic CN-CNT).
* OpenHVAC hardware integrates dedicated hardware level shifting to safely isolate the 3.3V ESP32 I/O lines from 5V bus spikes and floating voltages.
* The lines are normal-biased with pull-up resistors to prevent spurious serial frames during MCU reset.

### 2. Analog Power Monitoring (Rainbow Table Hardware Abstraction)
Power telemetry is decoupled from static YAML pinouts and driven by the C++ **Rainbow Table** contract (`components/openhvac_core/board_profile.h`):
* **Rev 1.0 (Output Rail Sense)**: Sensed through a 2× 100kΩ divider on `GPIO33` (`divider_ratio = 2.0f`). Acceptance window: $3.0\text{V} - 3.6\text{V}$.
* **Rev 1.1+ (Input Bus Sense)**: Sensed directly on the raw HVAC input line on `GPIO36` via $100\text{k}\Omega / 6.8\text{k}\Omega$ divider (`divider_ratio = 15.70588f`). Acceptance window: $4.2\text{V} - 24.0\text{V}$ (keeps buck converter above dropout floor across both 5V Daikin and 12V Mitsubishi systems).
* **Dynamic Reading**: `openhvac_core` samples the active ADC pin using `analogReadMilliVolts(hw.adc_pin)`, applying the ESP32's internal factory eFuse calibration curves and multiplying by the table's mathematically enforced divider ratio.
* **Home Assistant Entities**:
  * **`OpenHVAC Supply Voltage`**: Numeric measurement in Volts.
  * **`OpenHVAC Power Health`**: Dynamic status text (`"Healthy"`, `"Undervoltage (HVAC line below 4.2V buck dropout)"`, `"Brownout Risk"`).
  * **`OpenHVAC Power Supply Fault`**: Problem binary sensor alerting when supply voltage leaves the board's acceptance window.
  * **`OpenHVAC Power Topology`**: `"Internal 3.3V Rail"` vs `"HVAC Bus Line"`.

### 3. Factory & Diagnostic Interface
The board exposes `TX0` (`GPIO1`) and `RX0` (`GPIO3`) on a standardized test header:
* Allows initial factory provisioning without opening the enclosure.
* Outputs the bootloader banner, memory diagnostics, and live protocol packets at 115,200 baud.

---

## 🆔 Hardware Identity & Rainbow Table Silicon Architecture

To prevent software/hardware desynchronization, eliminate multi-binary firmware forks, and protect against flash corruption, OpenHVAC binds physical silicon identity to an immutable C++ **Rainbow Table** contract (`components/openhvac_core/board_profile.h`).

```text
┌────────────────────────────────────────────────────────────────────────┐
│                   THE OPENHVAC RAINBOW ARCHITECTURE                    │
└────────────────────────────────────────────────────────────────────────┘

  1. IMMUTABLE SILICON STRAP (ESP32 EFUSE_BLK3 / Factory NVS @ 0xf000)
     └── Read on boot: magic 0x48564143 ("HVAC"), pcb_minor (0=Rev 1.0, 1=Rev 1.1...)
                            │
                            ▼
  2. FLASH .RODATA RAINBOW CONTRACT (components/openhvac_core/board_profile.h)
     const BoardProfile HARDWARE_VARIANTS[] = {
       [0] = { "Rev 1.0", "OH-ESP32-R10", GPIO33,  2.0f,      3.0V-3.6V,  ... },
       [1] = { "Rev 1.1", "OH-ESP32-R11", GPIO36, 15.70588f,  4.2V-24.0V, ... },
     };
                            │
                            ▼
  3. UNIVERSAL PER-BRAND BINARY (One Firmware Runs on ALL PCB Spins)
     ├── openhvac-daikin.bin (Automatically detects Rev 1.0 or Rev 1.1 at 0ms)
     ├── Dynamic ADC: analogReadMilliVolts(hw.adc_pin) * hw.divider_ratio
     └── Safe Operating Windows: Auto-detects brownout / overvoltage limits
```

### 1. The Rainbow Table (`components/openhvac_core/board_profile.h`)
The Rainbow Table is baked directly into the binary's read-only data segment (`.rodata`). It is mathematically impossible for user resets or flash wear to corrupt pinouts or divider ratios.

| PCB Revision | Commercial SKU | ADC Pin | Resistor Ratio | Target Topology | Acceptance Range | Shifter Reset |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **Rev 1.0** | `OH-ESP32-R10` | `GPIO33` | $2.000\times$ ($100\text{k}\Omega / 100\text{k}\Omega$) | Internal 3.3V Rail | $3.0\text{V} - 3.6\text{V}$ | Hardwired |
| **Rev 1.1** | `OH-ESP32-R11` | `GPIO36` | $15.706\times$ ($100\text{k}\Omega / 6.8\text{k}\Omega$) | HVAC Bus Line | $4.2\text{V} - 24.0\text{V}$ | Optional |

### 2. Strapping Resolution Hierarchy (`BoardResolver::get()`)
On boot, `openhvac_core` resolves the active hardware contract using a 3-tier hierarchy:
1. **Tier 1 (eFuse OTP)**: Reads `EFUSE_BLK3` for magic `0x48564143` ("HVAC") and `pcb_minor`. Permanent, tamper-proof, and cannot be wiped.
2. **Tier 2 (Factory NVS `0xf000`)**: If eFuse is unburned (e.g. pilot boards), loads `board_rev_minor` from the dedicated `factory_cal` partition.
3. **Tier 3 (Safe Fallback)**: If running on a generic raw dev board, defaults safely to Index 0 (`Rev 1.0`).

### 3. Factory Calibration Partition (`factory_cal` @ `0xf000`)
The OpenHVAC partition table allocates a dedicated 16 KB read-only calibration partition:
* **Partition Offset**: `0xf000` (before the application partition `0x10000`).
* **Namespace**: `openhvac`
* **Canonical 7 Keys**:

| Key | Type | Size | Example | Purpose |
| :--- | :--- | :--- | :--- | :--- |
| `board_name` | `string` | 8 B | `"openhvac"` | Model family identifier |
| `board_rev_major` | `u8` | 1 B | `1` | Hardware major version |
| `board_rev_minor` | `u8` | 1 B | `0` | Hardware minor version |
| `cal_vref` | `u16` | 2 B | `1100` | Factory ADC reference voltage (mV) |
| `cal_divider` | `u16` | 2 B | `2000` | Fixed-point divider ratio ($2.000\times$) |
| `mfg_batch` | `string` | 7 B | `"2026-B1"` | Factory manufacturing lot code |
| `schema_version` | `u8` | 1 B | `1` | NVS layout schema version |

### 4. Diagnostic Supervisory Sensors in Home Assistant
OpenHVAC exposes full hardware telemetry directly to Home Assistant under the Diagnostic category:
* **`OpenHVAC Supply Voltage`**: Real-time line voltage measured dynamically from the active ADC pin.
* **`OpenHVAC Power Health`**: Human-readable diagnostic text (`"Healthy"`, `"Undervoltage (HVAC line below 4.2V buck dropout)"`, `"Brownout Risk"`).
* **`OpenHVAC Power Supply Fault`**: Problem binary sensor alerting when voltage leaves acceptance bounds.
* **`OpenHVAC Power Topology`**: `"Internal 3.3V Rail"` vs `"HVAC Bus Line"`.
* **`OpenHVAC Hardware Identity`**: `openhvac Rev 1.0 [OH-ESP32-R10] (Factory NVS)`
* **`OpenHVAC Build Tracking`**: `main@5f43ada-dirty` (Git branch, commit hash, and dirty status)
* **`OpenHVAC Boot Count`**: Total lifetime reboot counter persisted in RTC memory.
* **`OpenHVAC Last Reset Reason`**: Human-readable reboot reason (e.g. `Power-on Reset`, `Software Reset`, `Watchdog Reset`).
* **`OpenHVAC HVAC Library`**: Active integration and upstream protocol version.
