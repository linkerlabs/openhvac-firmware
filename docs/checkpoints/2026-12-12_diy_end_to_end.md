# Checkpoint 2026-12-12: DIY path, first end-to-end run

Status: **run on a real board; two defects found and fixed.** The board was an OpenHVAC board on the factory jig standing in
for a dev board: flash erased, then only what the DIY guide says. The HVAC side was the jig's Mitsubishi mock.

## What was run

| Step | Result |
| :--- | :--- |
| `build.py --brand mitsubishi` / `hisense` with a host ESPHome on Windows | built |
| Flash `factory.bin` to a blank board | halts, `UNPROVISIONED SILICON` (after the fix) |
| `build.py --factory-data rev1.0`, write it at `0x3FF000` | boots, `unsigned` |
| Setup hotspot `OpenHVAC <MAC6> Setup` | on the air (not joined) |
| Wi-Fi (credentials restored from a saved settings partition, not typed in) | online |
| HVAC link to the mock; Home Assistant | connected; the climate entity reads the mock |

## Defects fixed

| Defect | Cause | Guard |
| :--- | :--- | :--- |
| A native Windows build reported `generic` / `dev` and could compile out other features | ESPHome cannot load a precompiled header there, so files that did not include `esphome/core/defines.h` saw no `USE_*` or identity macro. Docker builds hid it | `tests/test_build_macro_includes.py`; staging refuses an image whose descriptor does not match the brand and version |
| A board without an identity rebooted every few seconds instead of halting | the halt loop did not feed the task watchdog | none (seen on the board) |

Also corrected: the DIY guide's order of steps, `esptool` install and command, Daikin (8E2) and Panasonic (8E1) serial
settings, an ESPHome "Adopt" step that the firmware does not offer, and the build output's missing identity step.

## Not tested

- Joining the hotspot and typing Wi-Fi credentials into the captive portal; adding a new device in Home Assistant.
- An over-the-air update onto a DIY image.
- `build.py -a run`, a downloaded release image with a DIY identity sector, Linux or macOS.
- A real ESP32 dev board and a real air conditioner.

## Open

- There is no way to update a DIY unit that Home Assistant has keyed, other than through Home Assistant; the guide only
  points to chapter 4.
