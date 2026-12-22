# Flashing: where to look

| Your hardware | Where |
| :--- | :--- |
| OpenHVAC PCB (**no USB port**): over the air, or by cable through the test pads | [Flashing the PCB](https://github.com/LinkerLabs/openhvac/blob/main/docs/flashing.md) |
| Self-built unit on an ESP32 dev board (its own USB socket) | [DIY guide](diy-guide.md#-building--flashing) |

**Never run `erase_flash`.** It destroys the `factory_data` identity sector at `0x3FF000`, and the board then halts as unprovisioned. On a LinkerLabs board that sector holds the factory signature.
