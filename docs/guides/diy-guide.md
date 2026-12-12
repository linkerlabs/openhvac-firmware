# OpenHVAC Community & DIY Guide

Build your own smart, 100% local HVAC controller using off-the-shelf components.

This guide provides everything you need to assemble, wire, compile, and flash **OpenHVAC** on generic ESP32 development hardware.

---

## 🔌 Hardware Bill of Materials (BOM)

To build a DIY OpenHVAC controller, you will need:

| Component | Recommended Specs | Purpose / Notes |
| :--- | :--- | :--- |
| **ESP32 Development Board** | ESP32-WROOM-32 / NodeMCU-32S (4MB Flash) | Microcontroller core running ESPHome. |
| **Logic Level Shifter** | 4-channel bidirectional (BSS138-based) | **Mandatory.** Bridges ESP32 3.3V GPIOs to HVAC 5V UART bus safely. |
| **Step-Down Buck Converter** | Mini DC-DC Buck (MP1584EN or similar) | Steps down the HVAC bus voltage (5V or 12V depending on brand) to 5V/3.3V. |
| **HVAC Wiring Harness** | JST connector matching your AC brand port | Plugs into your indoor AC control board (see connector table below). |
| **Wires & Breadboard / Protoboard**| Standard 2.54mm pitch jumper wires | For prototyping or permanent soldering. |

> [!CAUTION]
> **Never connect 5V HVAC serial lines directly to ESP32 pins.**  
> Most HVAC communication ports (Mitsubishi CN105, Daikin S21, Panasonic CN-CNT) operate at **5V TTL logic**. Directly connecting them to an ESP32 will damage the microcontroller's 3.3V input buffer over time. Always use a bidirectional level shifter.

---

## ⚡ Wiring Schematic

```text
  HVAC Indoor Unit Port                     Bidirectional                      ESP32 Development
      (5V Domain)                           Level Shifter                         Board (3.3V)
 ┌───────────────────┐                  ┌───────────────────┐                 ┌───────────────────┐
 │ 5V / 12V Power    ├─────[Buck]───────┤ HV Power (5V)     │                 │ VIN (5V Input)    │
 │                   │                  │                   │                 │                   │
 │ GND (Ground)      ├──────────────────┤ GND (HV Side)     │                 │ GND (Ground)      │
 │                   │                  │   Common GND ─────┼─────────────────┤                   │
 │ HVAC TX (Data Out)├──────────────────┤ HV1 (Input)       ├── LV1 (Output) ─┤ GPIO16 (HVAC RX)  │
 │                   │                  │                   │                 │                   │
 │ HVAC RX (Data In) ├──────────────────┤ HV2 (Output)      ├── LV2 (Input) ──┤ GPIO17 (HVAC TX)  │
 │                   │                  │                   │                 │                   │
 │                   │                  │ LV Power (3.3V) ──┼─────────────────┤ 3V3 (3.3V Output) │
 └───────────────────┘                  └───────────────────┘                 └───────────────────┘
```

### Pin Mapping Table (build profile `esp32_4mb`)

| ESP32 Pin | Function | Connects To |
| :--- | :--- | :--- |
| **`GPIO16`** | HVAC UART RX (Receive) | Level Shifter **LV1** $\rightarrow$ **HV1** $\rightarrow$ HVAC TX |
| **`GPIO17`** | HVAC UART TX (Transmit) | Level Shifter **LV2** $\leftarrow$ **HV2** $\leftarrow$ HVAC RX |
| **`GPIO2`**  | Status LED | Onboard LED (indicates boot & network activity) |
| **`3V3`**    | 3.3V Reference | Level Shifter **LV** (Low-Voltage reference pin) |
| **`GND`**    | Ground | Common Ground (HVAC GND, Level Shifter GND, ESP32 GND) |
| **`VIN`**    | 5V Power Input | Buck regulator output (or USB 5V during bench testing) |
| **`GPIO33`** | Buck ADC Monitor | **Required:** connect to the 3.3V rail via a 2x 100kΩ divider; left open, the board reports a power fault |

---

## 🏷️ Brand Connector Quick Reference

Daikin, Midea and Panasonic are experimental integrations (`yaml/experimental/`): there are no pre-built releases, so build them from source.

| Brand | Port Name | Connector Type | Baud Rate | Logic Level |
| :--- | :--- | :--- | :--- | :--- |
| **Mitsubishi Electric** | `CN105` | JST-PA 5-pin (2.0mm pitch) | 2400 baud, 8E1 | 5V TTL |
| **Daikin** | `S21` | JST-EH 5-pin (2.5mm pitch) | 2400 baud, 8E2 | 5V TTL |
| **Midea / Carrier / MrCool**| `SmartPort` / `Display` | JST-XH 4-pin or USB-A header | 9600 baud, 8N1 | 5V TTL |
| **Panasonic** | `CN-CNT` | JST-XHP 5-pin (2.5mm pitch) | 9600 baud, 8E1 | 5V TTL |
| **Hisense** | Internal port (`CN3`) | JST-XH 4-pin | 9600 baud, 8N1 | **RS-485**: add an auto-direction transceiver, do not wire the UART to it |

---

## 🛠️ Hardware Profile

OpenHVAC uses a single build profile: **`esp32_4mb`**.
Because the physical pinout of the custom OpenHVAC PCB was intentionally designed to use standard ESP32 development board pins (HVAC UART on `GPIO16`/`GPIO17`, LED on `GPIO2`), you don't need any special DIY profile. The default build targets work directly with off-the-shelf ESP32 DevKits.

---

> **This guide is for a self-built unit on an ESP32 dev board, which you flash over its USB socket. The OpenHVAC board has no
> USB port:** see [Flashing](flashing.md).

## 💻 Building & Flashing

You need `esptool` to write the board over USB:

```bash
pip install esptool
```

### Option A: Pre-Built Binaries (Easiest)

If you don't want to compile anything:
1. Download the pre-built `.factory.bin` for your brand from [GitHub Releases](https://github.com/LinkerLabs/openhvac-firmware/releases) (e.g. `openhvac-mitsubishi-*.factory.bin`).
2. Plug your ESP32 into your computer via USB.
3. Flash using `esptool`:
   ```bash
   python -m esptool --chip esp32 --port COM3 write_flash 0x0 openhvac-mitsubishi-<version>.factory.bin
   ```
   *(Replace `COM3` with `/dev/ttyUSB0` on Linux or `/dev/cu.usbserial-*` on macOS).*

---

### Option B: Local Build via `build.py`

If you want to compile locally or customize settings:

```bash
# 1. Install ESPHome (optional, Docker fallback will run automatically if omitted)
pip install esphome==2026.10.2

# 2. List all available brands and hardware boards
python build.py --list

# 3. Validate syntax without compiling
python build.py --brand mitsubishi -a config

# 4. Compile; the images land in diy/mitsubishi/
python build.py --brand mitsubishi

# 5. Flash the factory image
python -m esptool --chip esp32 --port COM3 write_flash 0x0 diy/mitsubishi/openhvac-mitsubishi-<version>.factory.bin
```

`build.py -a run` also flashes, but only with a host ESPHome: the Docker fallback cannot reach a serial port.

---

### Later updates (over the air)

Once the board is on your network, no USB cable is needed. Home Assistant creates the board's encryption key when you add
it, and from then on uploads must carry that key: update from Home Assistant, or see
[chapter 4](../04-updates-and-rollback.md).

---

## 🪪 Board identity (required, once)

Do this after flashing the firmware.

The firmware has to know which hardware it runs on. It reads that from a 4 KB `factory_data` sector that the firmware image
does **not** contain; without it the board halts at boot with `UNPROVISIONED SILICON DETECTED`.

Generate it from a clone of this repository (Python only, nothing is compiled). A dev board is `rev1.0`:

```bash
python build.py --factory-data rev1.0
python -m esptool --chip esp32 --port COM3 write_flash 0x3FF000 diy/openhvac-diy-rev1.0.factory_data.bin
```

OTA updates and re-flashing a `.factory.bin` leave it in place; `erase_flash` removes it. The board reports its identity as
`unsigned`, which is normal for a self-built unit. Do not write this file to a LinkerLabs board: it replaces the factory
signature.

---

## 🚀 First-Time Wi-Fi & Home Assistant Setup

1. **Power Up**: Connect your OpenHVAC module to power. The onboard LED will pulse.
2. **Join Setup AP**: On your phone or computer, connect to the Wi-Fi access point:  
   **`OpenHVAC <MAC6> Setup`** (the last six hex digits of the board's MAC, upper case, e.g. `OpenHVAC 9363A8 Setup`).
3. **Configure Wi-Fi**: The captive portal will open automatically. Select your home 2.4 GHz Wi-Fi network, enter your password, and click **Save**.
4. **Discover in Home Assistant**:
   * Open **Home Assistant** $\rightarrow$ **Settings** $\rightarrow$ **Devices & Services**.
   * OpenHVAC will appear automatically under **Discovered**!
   * Click **Configure**, assign it to a room (e.g. *Living Room*), and your climate dashboard is live.

---

## 🔧 Customizing Pins

If your DIY ESP32 board uses different pins for UART, you can override them in `yaml/board/esp32_4mb.yaml`:

```yaml
substitutions:
  # Change to any available hardware UART pins
  hvac_rx_pin: "GPIO21"
  hvac_tx_pin: "GPIO22"
  status_led_pin: "GPIO4"
```

---

## ❓ Troubleshooting

| Issue | Likely Cause | Solution |
| :--- | :--- | :--- |
| **No HVAC response / Bus Silent** | RX and TX lines swapped | Swap the wires between `LV1` and `LV2` on your level shifter. TX on the ESP32 must connect to RX on the AC. |
| **ESP32 reboots continuously** | Insufficient power rail | Standard HVAC ports provide limited current (typically 100mA–200mA). Ensure your buck converter is rated for $\ge 1\text{A}$ to handle ESP32 Wi-Fi bursts, or add a $470\mu\text{F}$ capacitor across VIN/GND. |
| **Garbled serial / Framing errors** | Missing common ground | Connect HVAC GND, Level Shifter GND, and ESP32 GND together. |
| **Status LED prevents boot** | Strapping pin conflict | `GPIO2` is an ESP32 strapping pin. Avoid adding heavy external pull-ups or loads to `GPIO2`. |
