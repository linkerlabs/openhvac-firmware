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

### 2. Power Rail Telemetry (Buck ADC)
The onboard 3.3V rail is monitored using `GPIO33` (ADC1 Channel 5):
* A precision resistor divider ($R_1 = 100\text{k}\Omega$, $R_2 = 100\text{k}\Omega$) cuts the rail voltage in half ($V_{\text{adc}} = V_{\text{rail}} / 2$).
* A $0.1\mu\text{F}$ capacitor suppresses high-frequency buck ripple and RF noise.
* In ESPHome, the sensor uses `multiply: 2.0` with `attenuation: 12db` to present real-time power rail health directly to Home Assistant under the Diagnostic category.

### 3. Factory & Diagnostic Interface
The board exposes `TX0` (`GPIO1`) and `RX0` (`GPIO3`) on a standardized test header:
* Allows initial factory provisioning without opening the enclosure.
* Outputs the bootloader banner, memory diagnostics, and live protocol packets at 115,200 baud.
