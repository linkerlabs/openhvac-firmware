# OpenHVAC Hardware Identity & Isolated NVS Architecture Plan

**Document Version:** 1.0.0  
**Target Board:** OpenHVAC Rev 1.0 (`yaml/board/rev1_0.yaml`)  
**Target MCU:** ESP32-WROOM-32UE (4MB Flash)  
**Status:** Approved Architecture / Implementation Plan  

---

## 1. Executive Summary & Problem Statement

In smart HVAC controllers deployed in the field, firmware binaries are frequently updated over-the-air (OTA) to add HVAC protocol support, fix climate state bugs, or enhance Home Assistant features. However, the **physical hardware attributes** (PCB revision, hardware serial, calibrated voltage references, manufacturing batch) are immutable physical realities tied to the specific printed circuit board assembly (PCBA).

### Core Challenges Addressed:
1. **The OTA Poisoning Risk:** If hardware identity is tightly coupled to the compiled application binary or if the firmware naively writes compiled defaults into internal storage on the fly, flashing a `rev1_0` OTA image onto a `rev1_1` physical board permanently corrupts the board's identity and sensor calibration.
2. **User Factory Reset Vulnerability:** ESPHome and Home Assistant network resets invoke `nvs_flash_erase()` on the default NVS partition. If factory calibration and hardware identity reside in the default partition, user resets wipe factory calibration.
3. **Silicon eFuse Hazards:** While eFuses are permanent, ESP32-WROOM-32UE modules frequently have factory Two-Point ADC calibration burned into `EFUSE_BLK3` by Espressif. Blindly burning custom eFuses risks collision, coding scheme conflicts, and renders boards non-reworkable.
4. **Toolchain Usability:** Maintaining raw Espressif CSV files (`key,type,encoding,value`) is error-prone and leads to drift between YAML board definitions and factory binaries.

---

## 2. Dedicated Flash Partition Layout (`yaml/board/partitions.csv`)

To ensure factory data survives lifetime user resets and firmware OTA cycles, OpenHVAC adopts a dedicated partition table with dual 1920 KB OTA application slots and an isolated 16 KB `factory_cal` partition:

```csv
# Name,        Type, SubType, Offset,   Size,     Flags
nvs,           data, nvs,     0x9000,   0x4000,   # 16 KB  - Runtime ESPHome storage (WiFi, state, user resets)
otadata,       data, ota,     0xd000,   0x2000,   # 8 KB   - Active OTA boot slot pointer
factory_cal,   data, nvs,     0xf000,   0x4000,   # 16 KB  - Isolated Hardware Identity & Calibration (Jig flashed)
phy_init,      data, phy,     0x13000,  0x1000,   # 4 KB   - RF PHY calibration
ota_0,         app,  ota_0,   0x20000,  0x1E0000, # 1920 KB - Primary firmware application slot
ota_1,         app,  ota_1,   0x200000, 0x1E0000, # 1920 KB - Secondary firmware application slot
```

### Partition Boundary Guarantees:
- **`nvs` (`0x9000`):** Managed exclusively by ESPHome runtime. Calling `nvs_flash_erase()` only clears this 16 KB sector.
- **`factory_cal` (`0xf000`):** Initialized separately via `nvs_flash_init_partition("factory_cal")`. Completely invisible to standard ESPHome network/reset routines.
- **`ota_0` / `ota_1` (`0x20000` / `0x200000`):** Symmetrical 1920 KB partitions accommodating full ESPHome builds including web servers, captive portals, and proprietary HVAC protocol stacks.

---

## 3. Hardware Identity & NVS Specification (`yaml/board/rev1_0.yaml`)

Each hardware board profile (`yaml/board/<board>.yaml`) serves as the **100% Single Source of Truth**. The dedicated `openhvac_nvs:` block defines the physical identity and baseline calibration directly inside the board file, completely eliminating redundant files and macro duplication:

```yaml
# ==============================================================================
# OpenHVAC Hardware Board Profile: Rev 1.0
# Target MCU: ESP32-WROOM-32UE (4MB Flash, External U.FL Antenna)
# ==============================================================================

openhvac_nvs:
  board_name: "openhvac-rev1_0" # Hardware model identity
  board_version: "1.0.0"        # PCB revision
  cal_vref: 1100                # Baseline bandgap ADC Vref in mV (1100 mV nominal)
  cal_divider: 2.0              # 2x 100k precision divider on 3V3 buck rail
  mfg_batch: "2026-B1"          # Production run identifier
  schema_version: 1             # Schema version for in-firmware migrations

substitutions:
  # Physical PCB Pinout Traces ONLY
  hvac_rx_pin: "GPIO16"
  hvac_tx_pin: "GPIO17"
  status_led_pin: "GPIO2"
  buck_adc_pin: "GPIO33"
  diag_tx_pin: "GPIO1"
  diag_rx_pin: "GPIO3"
```

---

## 4. Toolchain YAML-to-CSV & Dockerized NVS Generation

### 4.1. Architecture & Design Principles
1. **Zero External Python Dependencies:** The host machine executes standard Python library code only (`toolchain/nvs_generator.py`).
2. **Automatic Type Inference:** Translates human-readable YAML keys into Espressif's strict four-column CSV schema (`key,type,encoding,value`).
3. **Native Dockerized Espressif Generator:** Uses the official Espressif `nvs_partition_gen.py` bundled inside the cached ESPHome container (`/cache/idf/frameworks/5.5.6/components/nvs_flash/nvs_partition_generator/nvs_partition_gen.py`).

### 4.2. Type Inference Rules

| YAML Value | Inferred Type | Espressif Encoding | Example Input | Generated CSV Line |
| :--- | :--- | :--- | :--- | :--- |
| Integer ($0 \dots 255$) | `data` | `u8` | `schema_version: 1` | `schema_version,data,u8,1` |
| Integer ($256 \dots 65535$) | `data` | `u16` | `cal_vref: 1100` | `cal_vref,data,u16,1100` |
| Integer ($> 65535$) | `data` | `u32` | `boot_target: 100000` | `boot_target,data,u32,100000` |
| String | `data` | `string` | `board_version: "1.0.0"` | `board_version,data,string,1.0.0` |
| Float | `data` | `string` / `u16_scaled` | `cal_divider_ratio: 2.0` | `cal_divider_ratio,data,string,2.0` |

### 4.3. Pipeline Execution Flow
```mermaid
flowchart LR
    A["yaml/board/rev1_0_nvs.yaml"] -->|toolchain/nvs_generator.py| B[".build/transient_rev1_0.csv"]
    B -->|Docker: nvs_partition_gen.py| C["dist/openhvac-rev1_0.factory_nvs.bin"]
    D["yaml/board/partitions.csv"] -->|build.py compilation| E["dist/<brand>/openhvac-*.factory.bin"]
```

---

## 5. Architectural Refactoring: `openhvac_diag` ➔ `openhvac_core`

The existing `openhvac_diag` component encompasses board identity, power supervisor, UART physical layer watchdog, and boot diagnostics. Renaming it to **`openhvac_core`** reflects its role as the foundational platform supervisor.

### Module Reorganization:
```
components/openhvac_core/
├── __init__.py               # ESPHome Python codegen & schema validation
├── openhvac_core.h           # Core supervisor class definition
├── openhvac_core.cpp         # Main loop, ISR error registers, boot banner
├── hardware_identity.h       # Isolated NVS reader & fallback resolver
└── bus_supervisor.h          # UART framing/parity/break & polarity monitor
```

### YAML Service Reorganization:
- `yaml/services/diag.yaml` ➔ **`yaml/services/core.yaml`**
- Declared under `yaml/services/common.yaml` alongside Wi-Fi and Home Assistant API.

---

## 6. C++ Runtime Hardware Identity & Safety Guardrails

### 6.1. The Resolution Decision Matrix

```mermaid
flowchart TD
    Boot([MCU Boot]) --> MountNVS{Mount 'factory_cal'<br/>Partition?}
    MountNVS -- Failed / Corrupt --> CheckEFuse{eFuse BLK0/BLK3<br/>Valid?}
    MountNVS -- OK --> ReadNVS[Read 'board_version'<br/>and 'cal_vref']
    
    ReadNVS --> ValidateNVS{NVS Keys Valid?}
    ValidateNVS -- YES --> ApplyNVS["Apply Hardware Identity<br/>(Source: Factory NVS)"]
    ValidateNVS -- NO / Blank --> CheckEFuse
    
    CheckEFuse -- YES --> HealNVS["Auto-Heal NVS from eFuse<br/>Apply eFuse Identity"]
    CheckEFuse -- NO --> RAMFallback["Apply YAML Compiled Defaults in RAM<br/>(DO NOT WRITE TO NVS!)<br/>Set Alert: UNPROVISIONED_DEVICE"]
```

### 6.2. Strict Guardrail Against "OTA Poisoning"
- **Rule 1:** An OTA application binary must **NEVER** write its compiled defaults into `factory_cal` during startup.
- **Rule 2:** If `factory_cal` is blank or invalid, the firmware falls back to compiled YAML substitutions in volatile RAM only.
- **Rule 3:** If the running firmware target (`rev1_0`) differs from the hardware identity stored in `factory_cal` (`rev1_1`), Home Assistant reports a critical diagnostic problem sensor: `OpenHVAC Binary / Hardware Profile Mismatch`.

---

## 7. Future Maintenance & Field NVS Update Vectors

Because standard OTA only updates the active application partition (`ota_0`/`ota_1`), three non-invasive mechanisms are established for updating hardware NVS parameters in the field:

### Vector 1: In-Firmware Schema Migration (Autonomous)
If a future firmware update requires adding a new parameter or adjusting calibration across a known batch, `openhvac_core` checks `schema_version` on boot:
```cpp
if (stored_schema_version < 2) {
  nvs_handle_t handle;
  if (nvs_open_from_partition("factory_cal", "openhvac", NVS_READWRITE, &handle) == ESP_OK) {
    nvs_set_u16(handle, "cal_offset_mv", 12);
    nvs_set_u8(handle, "schema_version", 2);
    nvs_commit(handle);
    nvs_close(handle);
  }
}
```

### Vector 2: Protected Home Assistant Service Action (Remote Calibration)
An authenticated service exposed to Home Assistant allows technicians to recalibrate voltage rails over the local network:
```yaml
api:
  services:
    - service: calibrate_rail_voltage
      variables:
        measured_voltage_mv: int
      then:
        - lambda: |-
            id(openhvac_core_id)->set_calibrated_vref(measured_voltage_mv);
```

### Vector 3: Factory Diagnostic Console (Bench Servicing)
Through the dedicated hardware console on `GPIO1`/`GPIO3` (115200 baud), technicians can query and update parameters without re-flashing:
```text
> OPENHVAC GET_HW
[INFO] Board: openhvac-rev1_0, Version: 1.0.0, Vref: 1100 mV, Batch: 2026-B1
> OPENHVAC SET_VREF 1094
[SUCCESS] Vref calibrated to 1094 mV committed to factory_cal partition.
```

---

## 8. RP2040 Factory Test Jig Integration Workflow

*(Note: The `openhvac-factory-jig` codebase remains untouched; this architecture guarantees 100% compatibility with its hardware testing sequence).*

1. **Jig Clamp Down:** RP2040 test jig establishes contact with test pads (3V3, GND, UART0 TX/RX, GPIO2, GPIO33).
2. **Voltage Telemetry & Calibration:** Jig measures the actual 3.3V rail voltage via precision INA219.
3. **Flashing Command:** Jig flashes the complete partition set over CDC at 2 Mbps:
   ```bash
   esptool.py --port /dev/ttyACM0 --baud 2000000 write_flash \
     0x1000  bootloader.bin \
     0x8000  partitions.bin \
     0xf000  openhvac_rev1_0.factory_nvs.bin \
     0x20000 openhvac-mitsubishi-rev1_0.bin
   ```
4. **Live Silicon Trim (Optional Over UART0):** Jig sends `OPENHVAC SET_VREF <measured_mv>` to trim the bandgap to the exact silicon die characteristics.
5. **Functional Verification:** Jig audits boot banner, verifies UART communication, tests status LED, and logs unit serial to manufacturing records.

---

## 9. Implementation Roadmap

- [ ] **Step 1:** Create `yaml/board/rev1_0_nvs.yaml` with baseline identity parameters.
- [ ] **Step 2:** Add `yaml/board/partitions.csv` establishing the dedicated `factory_cal` partition layout.
- [ ] **Step 3:** Implement `toolchain/nvs_generator.py` for automated YAML-to-CSV conversion and Dockerized binary generation.
- [ ] **Step 4:** Refactor `components/openhvac_diag/` to `components/openhvac_core/` with dedicated NVS reader and safe fallback logic.
- [ ] **Step 5:** Rename `yaml/services/diag.yaml` to `yaml/services/core.yaml` and update YAML references.
- [ ] **Step 6:** Validate end-to-end build via `python build.py --brand mitsubishi -a config` and test compile.
