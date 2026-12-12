# OpenHVAC Hardware Specification

This document details the physical hardware design, pin assignments, electrical constraints, and peripheral interfaces for the **OpenHVAC Controller** platform.

---

## Hardware Revision 1.0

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

### 2. Analog Power Monitoring
Power telemetry is driven by the resolved hardware profile (`components/openhvac_core/modules/hardware/board_variants.h`), not by YAML pins:
* **Rev 1.0 (output rail sense):** the 3.3 V buck output is sensed on `GPIO33` through a 2x 100 kOhm divider (`divider_ratio = 2.0`) with a 0.1 uF filter capacitor. Acceptance window 3.0 V to 3.6 V.
* **Rev 1.1+ (input bus sense):** the raw HVAC input line is sensed on `GPIO36` through a 100 kOhm / 6.8 kOhm divider (`divider_ratio = 15.70588`). Acceptance window 4.2 V to 24.0 V, which keeps the buck converter above its dropout floor on both 5 V Daikin and 12 V Mitsubishi systems.
* **Reading:** the ADC value is read in millivolts with the ESP32 factory calibration curve applied by the HAL, multiplied by the profile's divider ratio, smoothed, and classified. See [`../indepth/power_monitoring.md`](../indepth/power_monitoring.md).
* **Home Assistant:** the `Power Supply Voltage` sensor, and the `power` / `live` telemetry slices (`power_status`: `nominal`, `rf_sag_warning`, `brownout_risk`), plus `power_fault_triggered` / `power_fault_cleared` events.

### 3. Factory & Diagnostic Interface
**There is no USB port.** `TX0` (`GPIO1`), `RX0` (`GPIO3`), `3V3`, `GND`, `EN` and `GPIO0` are test pads on the back of the board:
* The factory jig contacts them with pogo pins. Anyone else has to solder wires to them ([Flashing](../guides/flashing.md)).
* Outputs the bootloader banner, memory diagnostics, and live protocol packets at 115,200 baud.

---

## 🆔 Hardware Identity & Rainbow Table Silicon Architecture

One firmware binary per brand runs on every supported PCB revision. The board identity is read from silicon at boot and matched against an immutable table (the "Rainbow Table") that is compiled into read-only flash.

```text
  1. SILICON IDENTITY (read-only on the device)
     ├── eFuse BLK3 (12 bytes: revision, flags, build week, CRC-16)         -> optional, wins when valid
     └── factory_data partition @ 0x3FF000 (96-byte block)                  -> normal production identity
                            |
                            v
  2. RAINBOW TABLE in .rodata (components/openhvac_core/modules/hardware/board_variants.h)
       [0] Rev 1.0  OH-ESP32-R10  GPIO33   2.0x      3.0 V - 3.6 V
       [1] Rev 1.1  OH-ESP32-R11  GPIO36   15.706x    4.2 V - 24.0 V
                            |
                            v
  3. ONE BINARY PER BRAND: pins, divider and safe window come from the matched profile
```

| PCB Revision | Commercial SKU | ADC Pin | Divider | Target | Acceptance Range |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **Rev 1.0** | `OH-ESP32-R10` | `GPIO33` | 2.000x (100 kOhm / 100 kOhm) | Internal 3.3 V rail | 3.0 V - 3.6 V |
| **Rev 1.1** | `OH-ESP32-R11` | `GPIO36` | 15.706x (100 kOhm / 6.8 kOhm) | HVAC bus line | 4.2 V - 24.0 V |

### Resolution order (`resolve_board_descriptor()`)
1. **eFuse OTP:** valid `magic`, schema 2 and CRC-16 -> wins for revision, hardware flags and date. If a valid `factory_data` block disagrees on the revision or the flags, the conflict is flagged (RAM only, nothing is rewritten).
2. **Factory data partition:** a valid 96-byte block at `0x3FF000` -> normal production identity.
3. **Neither:** the board is *unprovisioned* and the firmware halts with a blinking LED until `factory_data` is flashed.
4. A revision that is not in the table runs on the newest known profile, reports `identity_status "unknown_revision"` and fires the `profile_mismatch` event once. It is not a hardware fault.

### What is stored where
The factory block carries only identity (revision, variant, build year and week, key id, SKU, hardware flags) and a signature field; it does **not** carry ADC calibration constants. Full layout, partition map and the tooling that writes it: [`../indepth/storage_and_partitions.md`](../indepth/storage_and_partitions.md). Behavior and open issues (for example, the signature is not verified on the device): [`../indepth/hardware_identity_and_provisioning.md`](../indepth/hardware_identity_and_provisioning.md).

### Diagnostic information in Home Assistant
The firmware publishes few native entities and exposes the rest on demand:
* **Entities:** `Power Supply Voltage`, `Internal Temperature`, `WiFi Signal`, `Uptime`, `Restart Controller` and the climate entity.
* **Telemetry service `request_telemetry`** with subpath `static` (identity, firmware, board, boot count, build time), `live`, `ota`, `power`, `bus` or `system`. Fields: [`../indepth/telemetry_and_diagnostics.md`](../indepth/telemetry_and_diagnostics.md) §3.3.
* **Events** `esphome.openhvac_event` for rollbacks, trials, safe recovery, power faults and bus link changes: [`../indepth/events_and_status_led.md`](../indepth/events_and_status_led.md).
