# Flashing: the OpenHVAC board has no USB port

> **The OpenHVAC board has no USB port.** Update it over the air. To flash it by cable you have to **solder wires to the test pads
> on the back of the board** and use a separate USB-to-UART adapter.

USB flashing instructions in these docs apply only to **self-built units on an ESP32 dev board**, which has its own USB socket
([DIY guide](diy-guide.md)).

| Your hardware | How to flash | Identity sector (`factory_data`) |
| :--- | :--- | :--- |
| OpenHVAC board, working | OTA (Home Assistant, or the update file) | written at the factory, OTA never touches it |
| OpenHVAC board, cannot be reached over the network | solder to the test pads, flash over UART | already on the board, leave it alone |
| Self-built unit on a dev board | the dev board's USB | you write it once: [Board identity](diy-guide.md#-board-identity-required-once) |

## Over the air (the normal way)

Use the update entity in Home Assistant, or upload an `*.ota.bin`. Nothing has to be opened or soldered. If the board lost
your Wi-Fi, join its setup hotspot first; that needs no cable either.

## By cable: soldering to the test pads (recovery only)

![Back of the board with the test pads (photo to be added)](../images/testpads-back.svg)

You need a soldering iron, thin wire and a USB-to-UART adapter with **3.3 V logic levels** (never 5 V).

| Test pad | Connect to the adapter | Notes |
| :--- | :--- | :--- |
| `GND` | `GND` | always first |
| `TX0` (`GPIO1`) | `RX` | crossed |
| `RX0` (`GPIO3`) | `TX` | crossed |
| `3V3` | `3V3` | only if the board is unplugged from the air conditioner and the adapter can supply at least 500 mA |
| `GPIO0` | `GND` while resetting | enters the bootloader; release afterwards |
| `EN` | `GND` briefly | resets the board |

1. Unplug the board from the air conditioner.
2. Solder the wires and power the board.
3. Hold `GPIO0` to `GND`, touch `EN` to `GND` and release it, then release `GPIO0`.
4. Write the firmware only:
   ```bash
   python -m esptool --chip esp32 --port <adapter port> write_flash 0x0 openhvac-<brand>-<version>.factory.bin
   ```
5. Reset (`EN`) and watch the console at 115200 baud.

**Never run `erase_flash`.** It destroys the signed `factory_data` sector at `0x3FF000`, and the board then halts as
unprovisioned. Writing a `.factory.bin` at `0x0` keeps that sector, but clears the saved Wi-Fi and settings.
