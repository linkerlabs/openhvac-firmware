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

### 2. Power Rail Telemetry & Live NVS Calibration (Buck ADC)
The onboard 3.3V rail is monitored using `GPIO33` (ADC1 Channel 5):
* A precision resistor divider ($R_1 = 100\text{k}\Omega$, $R_2 = 100\text{k}\Omega$) cuts the rail voltage in half ($V_{\text{adc}} = V_{\text{rail}} / 2$).
* A $0.1\mu\text{F}$ capacitor suppresses high-frequency buck ripple and RF noise.
* **Factory NVS Dynamic Filter**: Instead of a hardcoded constant multiplier, the ADC sensor filter calls the C++ supervisor:
  ```yaml
  filters:
    - lambda: 'return x * id(core_system)->get_cal_divider();'
  ```
  During production, the test jig measures the physical resistor tolerances and writes the exact fixed-point divider ratio (`cal_divider`, e.g. `2000` $\rightarrow 2.000\times$) to factory NVS. This eliminates analog offset errors without manual firmware patching.

### 3. Factory & Diagnostic Interface
The board exposes `TX0` (`GPIO1`) and `RX0` (`GPIO3`) on a standardized test header:
* Allows initial factory provisioning without opening the enclosure.
* Outputs the bootloader banner, memory diagnostics, and live protocol packets at 115,200 baud.

---

## 🆔 Hardware Identity & Silicon Architecture

To prevent software/hardware desynchronization and protect against dangerous flashing mistakes, OpenHVAC binds physical silicon identity to firmware via a dedicated architecture.

```text
┌────────────────────────────────────────────────────────────────────────┐
│             HARDWARE IDENTITY & SILICON ARCHITECTURE                   │
└────────────────────────────────────────────────────────────────────────┘

  AUTHORITATIVE BOARD PROFILE (yaml/board/rev1_0.yaml)
  ├── substitutions: (Pinouts: GPIO16, GPIO17, GPIO2, GPIO33, etc.)
  └── openhvac_nvs:  (Hardware Identity: board_name, board_rev "1.0", cal_divider)
                            │
                            ▼
  COMPACT 2-BYTE SILICON ENCODING (eFuse & Factory NVS @ 0xf000)
  ├── board_rev_major: 1 (u8)
  └── board_rev_minor: 0 (u8)
  └── Packed u16: (1 << 8) | 0 = 0x0100 (No string clutter in 32-byte eFuses!)
                            │
                            ▼
  ESP32 BOOT SUPERVISOR (components/openhvac_core/)
  ├── Reads silicon identity via nvs_get_u8()
  ├── Injects calibrated ADC multiplier into buck sensor
  └── Hardware Profile Mismatch Gate:
      If (compiled_target != physical_board) -> Alert Home Assistant!
```

### 1. Single Source of Truth (`yaml/board/<board>.yaml`)
Every physical hardware spin is defined in an isolated profile file:
* **Pinout mapping**: Injects `${hvac_tx_pin}`, `${hvac_rx_pin}`, `${buck_adc_pin}`, etc.
* **Silicon Identity**: Declares `openhvac_nvs` metadata consumed by both `toolchain/composer.py` and `toolchain/nvs_generator.py`.
* **Zero Hardcoded Dictionaries**: Python build tools consume board configuration strictly via `toolchain.config.load_board_profile(board)`.

### 2. PCB Revision Format: Strictly `MAJOR.MINOR`
Physical PCB revisions are declared strictly as `"MAJOR.MINOR"` strings (e.g. `"1.0"`, `"1.1"`).
* **No Patch Versions**: Electronic PCBs do not have patch versions (there is no "Rev 1.0.4" circuit board).
* **Fail-Fast Python Validation**: The toolchain validates `board_rev` with regex `^(\d+)\.(\d+)$`. Attempting to define a 3-part SemVer for hardware fails fast with an explanatory error.
* **Deconstructed Silicon Storage**: The toolchain deconstructs `"1.0"` into two 1-byte integers:
  $$\text{board\_rev\_major} = 1 \quad (\text{u8}), \quad \text{board\_rev\_minor} = 0 \quad (\text{u8})$$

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
| `cal_divider` | `u16` | 2 B | `2000` | Resistor divider ratio $\times 1000$ ($2.000\times$) |
| `mfg_batch` | `string` | 7 B | `"2026-B1"` | Factory manufacturing lot code |
| `schema_version` | `u8` | 1 B | `1` | NVS layout schema version |

### 4. Hardware Safety Watchdog & Profile Mismatch Gate
On boot, `openhvac_core.cpp` compares the compiled firmware target against the physical board revision read from NVS:
* **Mismatch Detection**: If an OTA firmware image built for `Rev 2.0` (with different GPIO pin assignments) is flashed onto a `Rev 1.0` PCB:
  ```text
  [E][openhvac.core:120]: CRITICAL: Firmware target (openhvac Rev 2.0) does NOT match physical board (openhvac Rev 1.0)!
  ```
* **Home Assistant Problem Entity**: The binary sensor `OpenHVAC Hardware Profile Mismatch` (`device_class: problem`) switches to `ON` immediately, warning the user before pin conflicts cause damage.

### 5. Diagnostic Supervisory Sensors in Home Assistant
OpenHVAC exposes full hardware telemetry directly to Home Assistant under the Diagnostic category:
* **`OpenHVAC Hardware Identity`**: `openhvac Rev 1.0 (Batch: 2026-B1)`
* **`OpenHVAC Build Tracking`**: `main@1230942-dirty` (Git branch, commit hash, and dirty status)
* **`OpenHVAC Boot Count`**: Total lifetime reboot counter persisted in RTC memory.
* **`OpenHVAC Last Reset Reason`**: Human-readable reboot reason (e.g. `Power-on Reset`, `Software Reset`, `Watchdog Reset`).
* **`OpenHVAC HVAC Library`**: Active integration and upstream protocol version.
