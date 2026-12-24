# OpenHVAC Hardware Specification

This document details the physical hardware design, pin assignments, electrical constraints, and peripheral interfaces for the **OpenHVAC Controller** platform.

---

## Hardware Revision 1.0

UART Rev 1.0 is built and is the only revision supported today. It is based on the **ESP32-WROOM-32UE** module. Schematic: [Rev 1.0](https://github.com/LinkerLabs/openhvac/blob/main/hardware/uart/rev1.0/OpenHVAC.pdf).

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
- Non-inverting level       Regulator (2x 100k         - 115200 Baud Console
  shifting (3.3V <-> 5V)    divider + 0.1µF cap)       - Programming pads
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
| **HVAC_RX** | `GPIO16` (U2RXD) | HVAC Serial Receive | Connected to the HVAC TX line through a series resistor and a BAV99 clamp. Not inverted. |
| **HVAC_TX** | `GPIO17` (U2TXD) | HVAC Serial Transmit | Connected to the HVAC RX line through two 2N7002 stages with a 3.3 V pull-up (not driven to 5 V). Not inverted. |
| **BUCK_ADC**| `GPIO33` (ADC1_CH5) | 3.3V Rail Voltage Monitor | Sensed through a 2× 100kΩ divider with a 0.1µF ceramic filter capacitor (`multiplier: 2.0`). R17 is 100 kΩ as in the schematic; the Rev 1.0 PCB file still labels it 150 kΩ. |
| **STATUS_LED**| `GPIO2` | Activity Indicator | Onboard LED. Active HIGH. Note: Strapping pin; kept floating/unloaded during power-on boot. The pin is Rev 1.0's; the firmware takes it from the board table. |
| **DIAG_TX** | `GPIO1` (TX0) | Debug Console Transmit | 115200 baud serial log output and factory flash programming. |
| **DIAG_RX** | `GPIO3` (RX0) | Debug Console Receive | Programming interface and factory tooling. |

---

## Subsystem Details

### 1. HVAC Level Shifter Interface
Different HVAC manufacturers use varying logic levels on their expansion headers (e.g., 5V TTL on Mitsubishi CN105, Daikin S21, and Panasonic CN-CNT).
* Rev 1.0 has separate discrete RX and TX circuits, both non-inverting. TX is two 2N7002 stages with a 3.3 V pull-up (the line is not driven to 5 V). RX is a series resistor with a BAV99 clamp.
* The lines are normal-biased with pull-up resistors to prevent spurious serial frames during MCU reset.
* For a DIY dev board, a bidirectional BSS138 module is a fine choice ([DIY guide](../guides/diy-guide.md)).

### 2. Analog Power Monitoring
Power telemetry and the status LED pin come from the board table (`components/openhvac_core/modules/hardware/board_variants.h`), not from YAML pins:
* **Rev 1.0 (output rail sense):** the 3.3 V buck output is sensed on `GPIO33` through a 2x 100 kOhm divider (`divider_ratio = 2.0`) with a 0.1 uF filter capacitor. Acceptance window 3.0 V to 3.6 V.
* **Rev 1.1 (not used until the revision is supported, see [the note below](#other-revisions-designed-not-built)):** the input from the unit is sensed on `GPIO32` through a 100 kOhm / 6.8 kOhm divider (ratio 15.706, acceptance window 4.2 V to 24.0 V, above the buck converter's dropout floor), and the 3.3 V rail on `GPIO34` (ratio 2.0). The power monitor reads one of them: the input.
* **Reading:** the ADC value is read in millivolts with the ESP32 factory calibration curve applied by the HAL, multiplied by the profile's divider ratio, smoothed, and classified. See [`../indepth/power_monitoring.md`](../indepth/power_monitoring.md).
* **Home Assistant:** the `Power Supply Voltage` sensor, and the `power` / `live` telemetry slices (`power_status`: `nominal`, `rf_sag_warning`, `brownout_risk`), plus `power_fault_triggered` / `power_fault_cleared` events.

### 3. Factory & Diagnostic Interface
**There is no USB port.** `TX0` (`GPIO1`), `RX0` (`GPIO3`), `3V3`, `GND`, `EN` and `GPIO0` are programming pads:

| Revision | Pads |
| :--- | :--- |
| Rev 1.0 | a row of six: `IO0`, `3V3`, `GND`, `RX0`, `TX0`, `EN` |
| Rev 1.1 (not built) | a 2x3 block; `GPIO0` is marked `BOOT` |

* At the factory they are contacted with pogo pins. By hand you solder wires to them: [test pads and cable flashing](https://github.com/LinkerLabs/openhvac/blob/main/docs/flashing.md#test-pads).
* The console outputs the bootloader banner, memory diagnostics, and live protocol packets at 115,200 baud.

---

## Other revisions (designed, not built)

| Board | State |
| :--- | :--- |
| UART Rev 1.1 | Designed, not built. The design uses `IO32` for input sense, `IO34` for rail sense, `IO13` for the LED, and both serial lines are inverted |
| RS485 Rev 1.1 | Designed, not built. SP3485 transceiver with the direction pin on `IO15`; the firmware does not drive it |

The firmware's board table has both, with the pins of the schematics. Their bus is not supported yet: such a board stays online
without the HVAC bus and without voltage measurement. Its status LED works.

Pin maps, circuits and open problems of both boards: [Rev 1.1 boards](hardware_rev1_1.md).

---

## 🆔 Hardware Identity & Rainbow Table Silicon Architecture

One firmware binary per brand runs on every supported PCB revision. The board identity is read from silicon at boot and matched against an immutable table (the "Rainbow Table") that is compiled into read-only flash.

```text
  1. SILICON IDENTITY (read-only on the device)
     ├── eFuse BLK3 (12 bytes: model, revision, flags, week, CRC-16)        -> optional, wins when valid
     └── factory_data partition @ 0x3FF000 (96-byte block)                  -> normal production identity
                            |
                            v
  2. RAINBOW TABLE in .rodata (components/openhvac_core/modules/hardware/board_variants.h)
       OH 1.0 UART   OH-ESP32-R10        LED GPIO2    GPIO33   2.0x      3.0 V - 3.6 V
       OH 1.1 UART   OH-ESP32-R11        LED GPIO13   GPIO32   15.706x   4.2 V - 24.0 V
       OH 1.1 RS485  OH-ESP32-R11-RS485  LED GPIO13   GPIO32   15.706x   4.2 V - 24.0 V
                            |
                            v
  3. ONE BINARY PER BRAND: the LED pin comes from the matched board; sense pins, divider and window on supported boards only
```

| PCB Revision | Commercial SKU | ADC Pin | Divider | Target | Acceptance Range |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **Rev 1.0** | `OH-ESP32-R10` | `GPIO33` | 2.000x (100 kOhm / 100 kOhm) | Internal 3.3 V rail | 3.0 V - 3.6 V |
| **Rev 1.1** | `OH-ESP32-R11` (UART), `OH-ESP32-R11-RS485` (RS485) | `GPIO32` | 15.706x (100 kOhm / 6.8 kOhm) | HVAC bus line | 4.2 V - 24.0 V |

### Resolution order (`resolve_board_descriptor()`)
1. **eFuse OTP:** valid `magic`, layout 3 and CRC-16 -> wins for model, revision, hardware flags 0-7 and date. If a valid `factory_data` block disagrees on the model, the revision or those flags, the conflict is flagged (RAM only, nothing is rewritten).
2. **Factory data partition:** a valid 96-byte block (version 2, CRC-32) at `0x3FF000` -> normal production identity.
3. **Neither:** the board is *unprovisioned* and the firmware halts with a console message until `factory_data` is flashed. No LED pin is driven.
4. A board that is not in the table (model, revision, RS485 flag) gets no profile and no LED pin. For an unknown revision the unit stays online without the HVAC bus, reports `identity_status "unknown_revision"` and fires the `profile_mismatch` event once. It is not a hardware fault. Which boards may use the bus: [hardware and factory](../07-hardware-and-factory.md#which-board-may-use-the-bus).

### What is stored where
The factory block carries only identity (revision, build year and week, key id, product model, hardware flags), a CRC-32 and a signature field; it does **not** carry ADC calibration constants. Full layout, partition map and the tooling that writes it: [`../indepth/storage_and_partitions.md`](../indepth/storage_and_partitions.md). Behavior and open issues (for example, the signature is not verified on the device): [`../indepth/hardware_identity_and_provisioning.md`](../indepth/hardware_identity_and_provisioning.md).

### Diagnostic information in Home Assistant
The firmware publishes few native entities and exposes the rest on demand:
* **Entities:** `Power Supply Voltage`, `Internal Temperature`, `WiFi Signal`, `Uptime`, `Restart Controller` and the climate entity.
* **Telemetry service `request_telemetry`** with subpath `static` (identity, firmware, board, boot count, build time), `live`, `ota`, `power`, `bus` or `system`. Fields: [`../indepth/telemetry_and_diagnostics.md`](../indepth/telemetry_and_diagnostics.md) §3.3.
* **Events** `esphome.openhvac_event` for rollbacks, trials, safe recovery, power faults and bus link changes: [`../indepth/events_and_status_led.md`](../indepth/events_and_status_led.md).
