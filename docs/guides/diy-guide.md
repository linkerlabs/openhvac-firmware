# OpenHVAC Community & DIY Guide

Build your own OpenHVAC adapter from off-the-shelf parts. Everything stays on your own network.

**First check your air conditioner** in the [compatibility checker](https://linkerlabs.github.io/openhvac/): it tells you the port and how far the firmware is.

**Prefab or DIY?** A prefab LinkerLabs board comes wired, flashed and with its identity, so you do not need this guide (assembled adapters are not on sale yet, shop link coming soon). For DIY: 1. build and wire it, 2. get an image, 3. flash it, 4. write the board identity, 5. plug it into the unit and connect it.

To wire it, follow our [Rev 1.0 schematic](https://github.com/LinkerLabs/openhvac/blob/main/hardware/uart/rev1.0/OpenHVAC.pdf) closely, or use a dev board with a proven non-inverting level shifter, as below. Do not copy Rev 1.1: it is designed but not built.

> [!WARNING]
> **Switch the air conditioner off at the breaker before you open it or plug anything in.** Flash the board on your desk first, and never have USB and the air conditioner's power connected at the same time.

---

## 🔌 Hardware Bill of Materials (BOM)

For a dev board build you need:

| Component | Recommended Specs | Purpose / Notes |
| :--- | :--- | :--- |
| **ESP32 Development Board** | ESP32-WROOM-32 / NodeMCU-32S (4MB Flash) | Microcontroller core running ESPHome. |
| **Logic Level Shifter** | 4-channel BSS138 module (non-inverting) | **Mandatory** on a UART unit. Bridges ESP32 3.3V GPIOs to the HVAC 5V UART safely. |
| **Step-Down Buck Converter** | Mini DC-DC Buck (MP1584EN or similar) | Steps down the HVAC bus voltage (5V or 12V depending on brand) to 5V/3.3V. |
| **HVAC Wiring Harness** | JST connector matching your AC brand port | Plugs into your indoor AC control board ([ports table](https://github.com/LinkerLabs/openhvac/blob/main/docs/compatibility.md#ports-at-a-glance)). |
| **Wires & Breadboard / Protoboard**| Standard 2.54mm pitch jumper wires | For prototyping or permanent soldering. |

> [!CAUTION]
> **Never connect 5V HVAC serial lines directly to ESP32 pins.**  
> UART ports (Mitsubishi CN105, Daikin S21, Panasonic CN-CNT, Midea) operate at **5V TTL logic**. Directly connecting them to an ESP32 will damage the microcontroller's 3.3V input buffer over time. Always use a level shifter.
> **Hisense is RS485:** add an external auto-direction RS485 transceiver in place of the level shifter. This is experimental; without the transceiver the unit does not answer.

---

## ⚡ Wiring Schematic

```text
  HVAC Indoor Unit Port                     BSS138 Level                       ESP32 Development
      (5V Domain)                             Shifter                             Board (3.3V)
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

## 🏷️ Ports and brands

Connector, baud rate and electrical type per brand are in one place: the [ports table](https://github.com/LinkerLabs/openhvac/blob/main/docs/compatibility.md#ports-at-a-glance). Daikin, Midea and Panasonic are experimental (`yaml/experimental/`). Hisense is RS485 and experimental on a UART board: it needs an external transceiver. The pin order differs per port: connect signal to signal, using the [wiring page](https://linkerlabs.github.io/openhvac/#wiring), and measure the voltages first. An OpenHVAC PCB has its connector in [CN105 order](https://github.com/LinkerLabs/openhvac/blob/main/hardware/uart/README.md#connector).

## 🛠️ Hardware Profile

OpenHVAC uses a single build profile: **`esp32_4mb`**.
Because the physical pinout of the custom OpenHVAC PCB was intentionally designed to use standard ESP32 development board pins (HVAC UART on `GPIO16`/`GPIO17`, LED on `GPIO2` for a `rev1.0` label), you don't need any special DIY profile. The default build targets work directly with off-the-shelf ESP32 DevKits.

---

## 💻 Building & Flashing

### Get an image

**Option A: a LinkerLabs image.** [GitHub Releases](https://github.com/LinkerLabs/openhvac-firmware/releases) has today only the Hisense test image (`hisense/v0.1.0-rc.2`, pre-release), which needs an external auto-direction RS485 transceiver. There is no Mitsubishi, Daikin, Midea or Panasonic image yet.

**Option B: build it yourself with `build.py`.**

```bash
# 1. Install ESPHome (optional, Docker fallback will run automatically if omitted)
pip install esphome==2026.10.2

# 2. List all available brands and hardware boards
python build.py --list

# 3. Validate syntax without compiling
python build.py --brand <brand> -a config

# 4. Compile; the images land in diy/<brand>/
python build.py --brand <brand>
```

### Flash it

A dev board is flashed over its own USB socket. An OpenHVAC PCB you assembled yourself has **no USB port**: flash it through the [test pads](https://github.com/LinkerLabs/openhvac/blob/main/docs/flashing.md#by-cable).

`<PORT>` is your serial port: `COM3` (Windows), `/dev/ttyUSB0` (Linux) or `/dev/cu.usbserial-*` (macOS).

```bash
pip install esptool

# downloaded image
python -m esptool --chip esp32 --port <PORT> write_flash 0x0 openhvac-<brand>-<version>.factory.bin
# image you built
python -m esptool --chip esp32 --port <PORT> write_flash 0x0 diy/<brand>/openhvac-<brand>-<version>.factory.bin
```

`build.py --brand <brand> -a run` also flashes a dev board, but only with a host ESPHome: the Docker fallback cannot reach a serial port.

**Never run `erase_flash`:** it removes the board identity sector.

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
python -m esptool --chip esp32 --port <PORT> write_flash 0x3FF000 diy/openhvac-diy-rev1.0.factory_data.bin
```

OTA updates and re-flashing a `.factory.bin` leave it in place; `erase_flash` removes it. The board reports its identity as
`unsigned`, which is normal for a self-built unit. Do not write this file to a LinkerLabs board: it replaces the factory
signature.

**Already have a board running `hisense/v0.1.0-rc.2` or older?** Its label is the old version, which newer firmware does not
accept (and old firmware does not accept the new one). The board would stop at boot. Run the `--factory-data` command again and
write the new file over the wires together with the new firmware. Do not update such a board over Wi-Fi first.

---

## 🚀 First-Time Wi-Fi & Home Assistant Setup

1. With the breaker off, plug the adapter into the unit, then switch the power on again. The onboard LED flashes slowly (half a second on, half a second off) while the unit waits for Wi-Fi ([all LED patterns](troubleshooting.md#what-the-status-led-means)).
2. Follow the [quick start](https://github.com/LinkerLabs/ha-linkerlabs/blob/main/docs/quick_start.md): install LinkerLabs Companion, join the adapter to your Wi-Fi through its **`OpenHVAC <MAC6> Setup`** hotspot (open on a self-built board) and add it from the sidebar.
3. In the setup wizard choose **Later** if your brand is not listed: it offers only brands with a published release, and your thermostat works without it.

Without LinkerLabs Companion the adapter also works as a plain ESPHome device: Home Assistant discovers it under **Settings > Devices & services**.

---

## 🔧 Customizing Pins

**The HVAC pins are fixed: RX is `GPIO16` and TX is `GPIO17`.** Wire your board to these two. The build stops if `hvac_rx_pin` or
`hvac_tx_pin` in `yaml/board/esp32_4mb.yaml` names another pin, because the firmware protects exactly these pins from being
taken over by a library.

`inverted: true` on a UART pin has no effect on the HVAC bus. If your unit needs an inverted line, use a
[recipe](../08-brands-and-recipes.md).

The status LED pin is not set in YAML: it is `led_pin` of your board in
[`board_variants.h`](../../components/openhvac_core/modules/hardware/board_variants.h) (`GPIO2` in the Rev 1.0 block). To use another
pin, change it there. Without a `factory_data` block the LED stays off.

---

## ❓ Troubleshooting

Wiring and power problems of a self-built board. For everything else see [Troubleshooting](troubleshooting.md).

| Issue | Likely Cause | Solution |
| :--- | :--- | :--- |
| **No HVAC response / Bus Silent** | RX and TX lines swapped | Swap the wires between `LV1` and `LV2` on your level shifter. TX on the ESP32 must connect to RX on the AC. |
| **ESP32 reboots continuously** | Insufficient power rail | Standard HVAC ports provide limited current (typically 100mA–200mA). Ensure your buck converter is rated for $\ge 1\text{A}$ to handle ESP32 Wi-Fi bursts, or add a $470\mu\text{F}$ capacitor across VIN/GND. |
| **Garbled serial / Framing errors** | Missing common ground | Connect HVAC GND, Level Shifter GND, and ESP32 GND together. |
| **Status LED prevents boot** | Strapping pin conflict | `GPIO2` is an ESP32 strapping pin. Avoid adding heavy external pull-ups or loads to `GPIO2`. |
