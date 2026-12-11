# OpenHVAC Compatibility Matrix & Protocol Specification

This document provides a comprehensive market and technical analysis of all HVAC manufacturers and protocols compatible with or targetable by the **OpenHVAC** platform. 

It maps each brand ecosystem to its physical connectors, electrical layer, baud rate framing, existing open-source libraries, and current hardware compatibility against **OpenHVAC Hardware Rev 1.0**.

---

## 1. Executive Summary & Hardware Layer Overview

OpenHVAC Rev 1.0 integrates an **ESP32-WROOM-32UE** paired with a wide-input switching buck converter (with ADC monitoring on `GPIO33`) and a dedicated **Hardware HVAC UART (`GPIO16` RX / `GPIO17` TX)** equipped with normal-biased bidirectional level shifting (3.3V $\leftrightarrow$ 5V).

```
                      +---------------------------------------+
                      |         OpenHVAC Hardware             |
                      |   ESP32-WROOM-32UE + Buck ADC (GPIO33) |
                      +---------------------------------------+
                                          |
                      +-------------------+-------------------+
                      |                                       |
                      v                                       v
          [Hardware UART0 (Console)]              [Hardware UART1 (HVAC)]
          - GPIO1 (TX0) / GPIO3 (RX0)             - GPIO16 (RX2) / GPIO17 (TX2)
          - 115200 baud factory / diag            - Level-shifted 3.3V <-> 5V
                      |                                       |
                      v                                       v
           Zero Logger Conflicts!                  Target HVAC Interfaces
```

### Compatibility Tiers Defined

| Tier | Interface Architecture | OpenHVAC Rev 1.0 Status | Description |
| :--- | :--- | :--- | :--- |
| **Tier 1** | **Direct TTL UART (5V / 3.3V)** | **Supported** | Direct connection to OpenHVAC level-shifted HVAC UART (`GPIO16/17`). |
| **Tier 2** | **RS-485 Differential Bus** | **Unsupported (Rev 1.0)** | Requires an external RS-485 transceiver (e.g., MAX3485 / SP3485). |
| **Tier 3** | **LIN / 1-Wire / SPI / Carrier**| **Unsupported (Rev 1.0)** | Requires specialized analog demodulation, LIN transceivers, or SPI. |

---

## 2. Tier 1: Direct Drop-in (Supported on Rev 1.0)

All systems in this tier communicate over standard asynchronous full-duplex serial (TTL 5V or 3.3V) and connect directly to OpenHVAC Rev 1.0 without extra external silicon.

| Brand / Ecosystem | OEM Protocol | Connector Type & Port Name | Default Pinout | UART Config | Community / ESPHome Driver | OpenHVAC Status |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **Mitsubishi Electric** | CN105 Protocol | **JST PAP-05V-S** (5-pin 2.0mm pitch)<br>Port: `CN105` | 1: 12V/5V<br>2: GND<br>3: 5V<br>4: TX (Unit $\rightarrow$ ESP)<br>5: RX (Unit $\leftarrow$ ESP) | 2400 baud<br>8 data bits<br>Parity: EVEN<br>1 stop bit | [`echavet/MitsubishiCN105ESPHome`](https://github.com/echavet/MitsubishiCN105ESPHome) | **Supported**<br>(`yaml/brands/mitsubishi.yaml`) |
| **Daikin** | S21 Serial | **JST EHR-5** (5-pin 2.5mm) or **JST PAP-05V-S** (2.0mm)<br>Port: `S21` or `X50A` | 1: GND<br>2: 5V<br>3: TX (Unit $\leftarrow$ ESP)<br>4: RX (Unit $\rightarrow$ ESP)<br>5: 12V / NC | 2400 baud<br>8 data bits<br>Parity: EVEN<br>2 stop bits | [`asund/esphome-daikin-s21`](https://github.com/asund/esphome-daikin-s21) or Faikin engine | **Experimental**<br>(`yaml/experimental/daikin.yaml`) |
| **Midea Ecosystem**<br>*(Midea, Carrier, MrCool, Pioneer, Senville, Bosch 3000i/5000i, Comfee, Kaysun, Lennox)* | Midea SmartPort / UART | **USB Type-A** (Female socket on display board) or **JST-XH 4-pin** (2.5mm)<br>Port: `SmartPort` / `CN3` | 1: 5V (VCC)<br>2: TX (9600 baud)<br>3: RX (9600 baud)<br>4: GND | 9600 baud<br>8 data bits<br>Parity: NONE<br>1 stop bit | Core ESPHome `platform: midea`<br>[`dudanov/MideaUART`](https://github.com/dudanov/MideaUART) | **Experimental**<br>(`yaml/experimental/midea.yaml`) |
| **Panasonic** | CN-CNT Serial | **JST PAP-05V-S** (5-pin 2.0mm pitch)<br>Port: `CN-CNT` / `CN-WLAN` | 1: 12V/5V<br>2: GND<br>3: TX (Unit $\rightarrow$ ESP)<br>4: RX (Unit $\leftarrow$ ESP)<br>5: Reset / 5V | 9600 baud<br>8 data bits<br>Parity: EVEN<br>1 stop bit | [`DomiStyle/esphome-panasonic-ac`](https://github.com/DomiStyle/esphome-panasonic-ac) | **Experimental**<br>(`yaml/experimental/panasonic.yaml`) |
| **Haier Ecosystem**<br>*(Haier, GE Appliances, Casarte, Candy)* | SmartAir2 / hOn Protocol | **USB Type-A** (Module port) or **JST-XH 4-pin** (2.5mm)<br>Port: `CN40` / Wi-Fi Slot | 1: 5V<br>2: TX (Green)<br>3: RX (White)<br>4: GND (Black) | 9600 baud<br>8 data bits<br>Parity: NONE<br>1 stop bit | Core ESPHome `platform: haier`<br>[`paveldn/haier-esphome`](https://github.com/paveldn/haier-esphome) | **Ready for Integration** (Native ESPHome) |
| **Gree Ecosystem**<br>*(Gree, Sinclair, Tosot, Cooper&Hunter, Daizuki, TGM, Viessmann Vitoclima)* | Gree Serial (Wi-Fi module port) | **JST-SM 4-pin** or **JST-ZH 4-pin** (1.5mm) / **PH 4-pin** (2.0mm)<br>Port: `CN1` / `CN2` / Wi-Fi | 1: 12V (or 5V)<br>2: GND<br>3: TX<br>4: RX | 4800 baud<br>8 data bits<br>Parity: EVEN<br>1 stop bit | [`piotrva/esphome_gree_ac`](https://github.com/piotrva/esphome_gree_ac)<br>[`gekkehenkie11/esphome_gree_ac`](https://github.com/gekkehenkie11/esphome_gree_ac) | **Ready for Integration** |
| **AUX Group**<br>*(AUX, Cecotec, Hyundai, Rotenso)* | AUX Serial | **JST-XH 4-pin** or **5-pin** (2.5mm)<br>Port: Wi-Fi Port | 1: 12V/5V<br>2: GND<br>3: TX<br>4: RX | 4800 baud<br>8 data bits<br>Parity: EVEN<br>1 stop bit | [`GrKoR/esphome_aux_ac_component`](https://github.com/GrKoR/esphome_aux_ac_component) | **Ready for Integration** |
| **TCL**<br>*(TCL, Delonghi, Thomson, retailer white-labels)* | TCL Serial | **JST-PH 4-pin** (2.0mm) or **JST-XH 4-pin** (2.5mm)<br>Port: `CN7` / Wi-Fi | 1: 5V<br>2: GND<br>3: TX<br>4: RX | 9600 baud<br>8 data bits<br>Parity: EVEN<br>1 stop bit | [`Kannix2005/esphome-tcl-ac`](https://github.com/Kannix2005/esphome-tcl-ac) | **Ready for Integration** |
| **Sharp / Bosch Group**<br>*(Sharp, Bosch Climate 6000i/8100i, Buderus Logacool, IVT Aero)* | Sharp UART | **JST-XH 4-pin** (2.5mm) or **JST-PH 4-pin** (2.0mm)<br>Port: `CN-WIFI` | 1: 5V<br>2: GND<br>3: TX<br>4: RX | 9600 baud<br>8 data bits<br>Parity: EVEN<br>1 stop bit | [`sven819/SharpClimateUART-ESPHome`](https://github.com/sven819/SharpClimateUART-ESPHome) | **Ready for Integration** |
| **Toshiba**<br>*(Suzumi, Daiseikai, Shorai)* | TCC-Link / Serial | **JST-PH 5-pin** (2.0mm) / 4-pin Header<br>Port: `CN001` / `CN100` | 1: 5V<br>2: GND<br>3: TX<br>4: RX | 9600 baud<br>8 data bits<br>Parity: EVEN<br>1 stop bit | [`pedobry/esphome_toshiba_suzumi`](https://github.com/pedobry/esphome_toshiba_suzumi) | **Ready for Integration** |
| **Hitachi** | H-Link CN7 Serial | **JST PAP-05V-S** (5-pin 2.0mm) or **JST-XH 4-pin**<br>Port: `CN7` (SPX-WFG01/02 interface) | 1: 12V/5V<br>2: GND<br>3: TX<br>4: RX | 9600 baud<br>8 data bits<br>Parity: ODD<br>1 stop bit | [`lumixen/esphome-hlink-ac`](https://github.com/lumixen/esphome-hlink-ac) | **Ready for Integration** |
| **Airton** | Airton Serial 0x21 | **JST-XH 4-pin** (2.5mm)<br>Port: Wi-Fi Port | 1: 12V/5V<br>2: GND<br>3: TX<br>4: RX | 9600 baud<br>8 data bits<br>Parity: NONE<br>1 stop bit | Core ESPHome `platform: airton_serial` | **Ready for Integration** (Native ESPHome) |
| **Fujitsu General**<br>*(Fujitsu, General, Fuji Electric)* | FGLair Serial | **JST PAP-04V-S** (4-pin 2.0mm pitch)<br>Port: `CN6` (UTY-TFSXW1 interface) | 1: 12V/5V<br>2: GND<br>3: TX<br>4: RX | 9600 baud<br>8 data bits<br>Parity: NONE<br>1 stop bit | [`xangin/FujitsuAC_ESPhome`](https://github.com/xangin/FujitsuAC_ESPhome) | **Ready for Integration** |

---

## 3. Tier 2: RS-485 Differential Bus (Unsupported on Rev 1.0)

> [!WARNING] Hardware Prerequisite  
> These systems transmit differential data over a 2-wire balanced line ($A / B$). Connecting them directly to OpenHVAC Rev 1.0 will not work and could damage the MCU. They require an intermediate RS-485 transceiver (such as **MAX3485** or **SP3485** with automatic direction control).

| Brand / Ecosystem | OEM Protocol | Connector Type & Port Name | Default Pinout | UART Config | Community / ESPHome Driver | OpenHVAC Status |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **Hisense Ecosystem**<br>*(Hisense, Kelon, Gorenje, ASKO, York residential)* | AEH-W4 Module Protocol | **JST-XH 4-pin** (2.5mm) or **JST-PH 4-pin**<br>Port: `CN3` (AEH-W441 slot) | 1: 12V (or 5V)<br>2: GND<br>3: RS485-A<br>4: RS485-B | 9600 baud<br>8 data bits<br>Parity: NONE<br>1 stop bit | [`akrabi/hisense_ac_esphome`](https://github.com/akrabi/hisense_ac_esphome)<br>[`Druidblack/AC-Hisense`](https://github.com/Druidblack/AC-Hisense) | **Unsupported on Rev 1.0**<br>*(Firmware ready in `yaml/brands/hisense.yaml`, requires external transceiver)* |
| **Samsung**<br>*(WindFree, CAC, DVM S, EHS Heat Pumps)* | NASA Protocol & Non-NASA | **2-pin / 4-pin Screw Terminal** or JST Header<br>Port: `F1 / F2` (Outdoor/Indoor Bus) | 1: F1 (RS485-A)<br>2: F2 (RS485-B)<br>3: VCC (optional)<br>4: GND (optional) | 9600 baud<br>8 data bits<br>Parity: NONE<br>1 stop bit | [`mihlit/esphome_samsung_ac`](https://github.com/mihlit/esphome_samsung_ac)<br>[`Beormund/esphome-samsung-nasa`](https://github.com/Beormund/esphome-samsung-nasa)<br>[`paolostivanin/nasactl`](https://github.com/paolostivanin/nasactl) | **Unsupported on Rev 1.0**<br>*(Requires RS-485 Transceiver)* |
| **Gree Commercial / VRF** | Modbus RTU (COM-BMS) | **2-pin Screw Terminal** or 4-pin terminal block<br>Port: `COM-BMS` / `CN3` | 1: RS485-A<br>2: RS485-B<br>3: GND (Shield) | 9600 baud<br>8 data bits<br>Parity: NONE<br>1 stop bit | [`sgtaziz/esphome_gree_modbus`](https://github.com/sgtaziz/esphome_gree_modbus) | **Unsupported on Rev 1.0**<br>*(Requires RS-485 Transceiver)* |
| **LG Electronics (Commercial)** | LGAP / PI-485 Bus | **Screw Terminal Block** on Outdoor Unit / PI-485 board<br>Port: `SODU / CEN` | 1: BUS-A (RS485-A)<br>2: BUS-B (RS485-B) | 9600 baud<br>8 data bits<br>Parity: NONE<br>1 stop bit | [`jourdant/esphome-lgap`](https://github.com/jourdant/esphome-lgap) | **Unsupported on Rev 1.0**<br>*(Requires RS-485 Transceiver)* |
| **Carrier Commercial** | Modbus RTU / CCN | **Screw Terminal Block**<br>Port: `RS485 / Comm` | 1: Net+ (A)<br>2: Net- (B)<br>3: Ground | 9600 / 19200 baud | ESPHome core `modbus_controller` | **Unsupported on Rev 1.0**<br>*(Requires RS-485 Transceiver)* |

---

## 4. Tier 3: LIN, 1-Wire, Synchronous SPI & Proprietary (Unsupported on Rev 1.0)

> [!CAUTION] Custom Front-End Required  
> These systems use non-standard electrical protocols (12V single-wire LIN, synchronous SPI clocking, or DC power line modulation) and cannot be interfaced using standard UART transceivers without custom front-end analog circuits.

| Brand / Ecosystem | OEM Protocol | Connector Type & Port Name | Physical Layer Specification | Community / ESPHome Driver | OpenHVAC Status |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **Mitsubishi Heavy Industries (MHI)**<br>*(SRK, SRC series)* | MHI Serial / CNS | **JST PAP-05V-S** (5-pin 2.0mm pitch)<br>Port: `CNS` | Synchronous SPI-like bus (SCK, MOSI, MISO, 5V, GND) | [`coofercat/mhi-ac-esphome`](https://github.com/coofercat/mhi-ac-esphome)<br>[`absalom-muc/MHI-AC-Ctrl`](https://github.com/absalom-muc/MHI-AC-Ctrl) | **Unsupported on Rev 1.0**<br>*(Requires SPI hardware pins & clock synchronization)* |
| **LG Electronics (Residential)** | LG Wired Controller Bus<br>*(PREMTB100, PREMTA200)* | **3-Wire Screw Terminal** or header<br>Port: Wall Controller Terminal | 12V Single-Wire Half-Duplex LIN-like serial (13-byte or 6-byte frames) | [`JanM321/esphome-lg-controller`](https://github.com/JanM321/esphome-lg-controller)<br>[`Flameeyes/esphome-lg-pqrcuds0`](https://github.com/Flameeyes/esphome-lg-pqrcuds0) | **Unsupported on Rev 1.0**<br>*(Requires 12V LIN transceiver like TJA1020/MCP2025)* |
| **Fujitsu Halcyon (Wired Bus)** | Halcyon 3-Wire Bus | **3-Wire Screw Terminal** (Terminals 1, 2, 3) | 12V Single-Wire serial communication bus | [`FujiHeatPump/esphome-fujitsu`](https://github.com/FujiHeatPump/esphome-fujitsu) | **Unsupported on Rev 1.0**<br>*(Requires LIN transceiver circuit)* |
| **Daikin P1/P2**<br>*(SkyAir, VRV, Daikin Altherma)* | Daikin Home Bus System (HBS) | **2-Wire Non-Polarized Screws**<br>Port: `P1 / P2` | 16V DC Power-Modulated Differential Bus (Data modulated on DC power) | Arnold Niessen P1P2 Bridge / discrete comparator frontend | **Unsupported on Rev 1.0**<br>*(Requires dedicated demodulator IC MM1192 or discrete analog comparator)* |

---

## 5. Architectural Recommendations for Next Hardware Iteration

1. **Firmware Expansion (Rev 1.0)**:
   - Add Tier 1 YAML profiles into `yaml/brands/` for **Haier**, **Gree**, **AUX**, **TCL**, and **Sharp/Bosch**.
   - These expand OpenHVAC's out-of-the-box compatibility to cover ~80% of residential mini-splits without any hardware revision.

2. **Hardware Revision (Rev 1.1 / Rev 2.0)**:
   - Add an onboard **MAX3485** (or **SP3485**) 3.3V RS-485 transceiver with automatic transmit-enable (auto-direction control via TX line).
   - Provide a 3-pin solder jumper or miniature slide switch to route `GPIO16 (RX)` and `GPIO17 (TX)` either to:
     - **Position A (Default)**: Normal-biased 5V TTL level shifter (Tier 1).
     - **Position B**: RS-485 Differential A/B driver (Tier 2 - unlocking Samsung NASA, Hisense, and Modbus).
