<div align="center">

# OpenHVAC

### Commercial Open-Source Smart HVAC Controller for Home Assistant

**100% Local Control &bull; Powered by ESPHome &bull; Zero Cloud &bull; Factory Tested by [LinkerLabs](https://github.com/LinkerLabs)**

[![ESPHome](https://img.shields.io/badge/ESPHome-stable-blue?logo=esphome)](https://esphome.io)
[![Home Assistant](https://img.shields.io/badge/Home%20Assistant-Auto--Discovery-brightgreen?logo=home-assistant)](https://www.home-assistant.io)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)
[![Hardware: LinkerLabs](https://img.shields.io/badge/Hardware-LinkerLabs%20Rev%201.0-orange)](#-get-the-hardware)

</div>

## 🌟 Overview

**OpenHVAC** turns your mini-split air conditioner or heat pump into a first-class, fully local smart climate device inside **Home Assistant**.

Unlike vendor Wi-Fi modules that rely on sluggish cloud servers, subscription paywalls, or privacy-invasive telemetry, OpenHVAC communicates directly over your HVAC unit's native internal serial bus. Responses are instantaneous, reliable, and completely functional even if your internet connection goes down.

### Why OpenHVAC?

* **⚡ Zero Cloud & 100% Local**: Works locally over your LAN using ESPHome’s native API. No cloud outages, no vendor subscriptions.
* **🏠 Seamless Home Assistant Integration**: Discovered automatically. Exposes rich climate controls, vane positions, fan modes, room temperature, and system diagnostics.
* **📶 External U.FL Antenna**: Eliminates the Wi-Fi dropouts common with internal PCB antennas encased inside metal HVAC chassis or wall cutouts.
* **🛡️ Production-Grade Hardware**: Features onboard bidirectional level shifting (3.3V $\leftrightarrow$ 5V) to protect your AC mainboard, plus active power rail monitoring.
* **🔄 Two Paths to Enjoy**: Buy pre-assembled, factory-tested hardware from [**LinkerLabs**](https://github.com/LinkerLabs) or flash your own DIY hardware with our open-source toolchain.

---

## ❄️ Supported Brands & Protocols

OpenHVAC ships with ready-to-use firmware builds for popular HVAC protocols:

| Brand | Internal Port | Protocol & Capabilities | Status |
| :--- | :--- | :--- | :--- |
| **Mitsubishi Electric** | `CN105` | Full climate control, horizontal & vertical vane select, outdoor temp, compressor frequency | ✅ Ready |
| **Daikin** | `S21` | Full climate control, target temp, fan speed, operation modes | ✅ Ready |
| **Midea** *(Carrier, Pioneer, MrCool, Senville)* | `SmartPort` / `UART` | Native ESPHome Midea protocol, full HVAC mode & temperature control | ✅ Ready |
| **Panasonic** | `CN-CNT` | Full climate control, swing modes, target temperature | ✅ Ready |

*Need support for another brand (Fujitsu, Toshiba, LG)? See our [Brand Contribution Guide](docs/adding-brands.md).*

---

## 🛒 Get the Hardware

<p>
  <img src="assets/OpenHVAC_Board.png" alt="OpenHVAC Hardware Board" width="720" />
</p>

### 1. Official Pre-Fabricated Hardware from [LinkerLabs](https://github.com/LinkerLabs) (Recommended)

[LinkerLabs](https://github.com/LinkerLabs) manufactures ready-to-install, commercial-grade OpenHVAC controller boards:

* **Pre-Flashed & Calibrated**: Shipped with firmware tailored to your brand, tested on real HVAC test fixtures.
* **Plug & Play Harnesses**: Comes with the correct pre-terminated wiring harness for your AC internal port (CN105, S21, etc.).
* **External High-Gain Antenna**: Includes an external IPEX antenna to guarantee rock-solid Wi-Fi coverage through the AC indoor chassis.
* **Onboard Power Rail Health**: Factory-calibrated voltage monitoring sensor reporting directly to Home Assistant.

> 📦 **Where to Buy**: Visit [LinkerLabs](https://github.com/LinkerLabs) or contact LinkerLabs hardware distribution to order pre-assembled units.

### 2. DIY & Self-Built

OpenHVAC is 100% open-source! If you prefer to assemble your own module using a generic ESP32 development board (NodeMCU-32S, ESP32-WROOM-32, etc.) and a level shifter:
* Select the **`diy_esp32`** board profile.
* Follow our step-by-step **[Community & DIY Guide](docs/diy-guide.md)** for bill of materials, schematics, and level shifter wiring.
* Compile and flash directly using `python build.py --brand <brand> --board diy_esp32`.

---

## 🛠️ Building & Flashing

OpenHVAC provides multiple paths to flash and build firmware:

### Method 1: Pre-Built Binaries (Wire Flashing via FTDI / esptool)
Pre-compiled `.factory.bin` images for every brand are available on our [GitHub Releases](https://github.com/LinkerLabs/openhvac-firmware/releases) page.
* **On LinkerLabs hardware**: Connect an external USB-to-UART adapter (FTDI / CP2102) to the `TX0`, `RX0`, and `GND` header pins.
* **On DIY boards**: Connect via onboard micro-USB / USB-C.
* Flash with standard `esptool`:
  ```bash
  esptool.py --chip esp32 --port COM3 write_flash 0x0 openhvac-mitsubishi.factory.bin
  ```

### Method 2: Local Compilation (Python CLI or ESPHome)
You can compile any brand on your own machine. The lightweight `build.py` tool works directly with native host ESPHome (`pip install esphome`) or Docker:

```bash
# List all supported HVAC brands and hardware profiles
python build.py --list

# Validate configuration syntax without compiling
python build.py --brand mitsubishi -a config

# Compile firmware for official LinkerLabs hardware
python build.py --brand mitsubishi

# Compile firmware for generic DIY ESP32 hardware
python build.py --brand mitsubishi --board diy_esp32

# Compile and immediately upload to a connected device
python build.py --brand mitsubishi -a run
```

---

## 🚀 Quick Start Guide

### Step 1: Connect to your AC Unit
1. Disconnect power to your indoor HVAC unit at the circuit breaker.
2. Open the front cover to access the indoor control board.
3. Locate the communication port (`CN105`, `S21`, `CN-CNT`, or `SmartPort`).
4. Plug in the OpenHVAC harness and route the external antenna outside the metal shield.
5. Restore power. The onboard status LED will blink, indicating boot.

### Step 2: Configure Wi-Fi via Captive Portal
1. On your phone or laptop, look for the Wi-Fi network named **`OpenHVAC <Brand> Setup`**.
2. Connect to it; a captive portal page will open automatically.
3. Select your home Wi-Fi network, enter your password, and click **Save**.
4. OpenHVAC will reboot and connect to your local network.

### Step 3: Add to Home Assistant
1. Open your **Home Assistant** dashboard.
2. Navigate to **Settings** $\rightarrow$ **Devices & Services**.
3. OpenHVAC will appear automatically in the **Discovered** section!
4. Click **Configure**, assign the unit to a room, and you're done!

---

## 📱 Features in Home Assistant

Once added, OpenHVAC exposes rich controls and telemetry directly in your dashboard:

* **Climate Entity**: Target temperature (0.5 °C steps), Operation modes (Heat, Cool, Dry, Fan Only, Auto, Off), and Fan speeds.
* **Vane & Airflow Controls**: Vertical and horizontal swing or vane position selectors.
* **Diagnostic Telemetry**:
  * **3.3V Rail Voltage**: Real-time voltage monitor from the onboard buck regulator.
  * **Wi-Fi Signal (RSSI)** and **Uptime**.
  * **Outdoor Ambient Temperature** and **Compressor Frequency** *(on supported models)*.
  * **Firmware Version**, **Hardware Revision**, and **ESPHome Version**.
  * **Remote Restart** button.

---

## 🔄 Firmware Updates

OpenHVAC supports seamless wireless updates:

* **Home Assistant 1-Click Update**: Update directly from Home Assistant when new releases are published.
* **ESPHome Dashboard**: Adopt OpenHVAC into your existing ESPHome dashboard for wireless over-the-air (OTA) updates.
* **Web Flasher (USB / Factory Jig)**: Flash `.factory.bin` images over USB or serial jig via modern Chromium browsers using ESP Web Tools or `build.py`.

---

## 📚 Technical Documentation

For developers and makers, detailed technical guides are available in the [`docs/`](docs/) directory:

* ⚙️ **[Firmware Architecture & Mechanics](docs/firmware.md)** — Architectural overview, TCP/UDP ports, supervisory subsystems, and runtime mechanics.
* 🛠️ **[Community & DIY Guide](docs/diy-guide.md)** — Step-by-step DIY hardware build: BOM, level shifter schematic, and pinouts.
* 🔌 **[Hardware Specification](docs/hardware.md)** — Pinouts, Rev 1.0 schematic notes, level shifting, ADC calibration, and RF antenna guidance.
* 💻 **[Developer Guide](docs/development.md)** — Target composition, ESPHome environment, and CLI commands.
* ➕ **[Adding New HVAC Brands](docs/adding-brands.md)** — Step-by-step guide to integrate new HVAC protocols into OpenHVAC.
* 🏭 **[Production & Manufacturing Toolchain](production/README.md)** — LinkerLabs factory test jigs, NVS calibration binary generation, and fleet release automation.

---

## 🤝 Community & Support

* **Issues & Discussions**: Open an issue or join discussions in this repository.
* **ESPHome Community**: Connect with the community on the [ESPHome Discord](https://discord.gg/khAMKbt).
* **Hardware Inquiries**: Reach out to [LinkerLabs](https://github.com/LinkerLabs) for bulk orders, custom harnesses, or commercial integration.

---

## 📄 License

OpenHVAC is licensed under the [MIT License](LICENSE).
Built with ❤️ for the open-source home automation community.
