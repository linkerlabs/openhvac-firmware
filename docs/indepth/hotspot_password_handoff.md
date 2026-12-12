# Per-device setup hotspot password (handoff from the jig side)

Status (2026-12-02): **owner decided to do it before the January testers. Firmware part implemented (host tests); not tested on a
board.** The jig part is built (see `checkpoint.md`).

## Owner decisions (2026-12-02)

| Question | Decision |
| :--- | :--- |
| Timing | before the testers |
| How the user gets the password | a label printed by the jig, with a test of it: jig work |
| No block or an invalid one | the hotspot stays open |

## Goal

The factory jig writes a per-device WPA2 password into `factory_data`; the firmware applies it to the setup hotspot. The jig
derives it from the chip MAC and a private secret. The firmware only reads it: no derivation, no secret.

## Layout (second block, byte 96 of `factory_data`, outside the signed 96 bytes)

| Offset | Size | Field |
| :--- | :--- | :--- |
| 96 | 4 | magic: ASCII "OHAP" (`4F 48 41 50`) |
| 100 | 2 | struct_version = 1 |
| 102 | 2 | password_len (8..24; the jig writes 12) |
| 104 | 24 | password: ASCII, NUL padded |
| 128 | 4 | crc32 of bytes 96..127, same value as Python `zlib.crc32` |

Little-endian, packed, 36 bytes (`<IHH24sI`). The existing 96-byte block does not change.

## Firmware tasks

1. Add the packed struct and its offset to `factory_data.h`, with a `static_assert` on the size.
2. Add a pure validator: magic, version, length, printable ASCII, NUL padding, CRC.
3. Before Wi-Fi setup, if the block is valid: `get_ap()`, `set_password()`, `set_ap()` on the Wi-Fi component. No ESPHome patch.
4. No block or an invalid one: the hotspot stays open (existing and DIY boards).
5. Never put the password in telemetry, events, diagnostics (port 8888) or `id_block`. ESPHome's own UART line is accepted.
6. Extend `toolchain/factory_contract.py` so `contract/factory_data.json` gains `ap_password` with `offset`, `magic`,
   `struct_version`, `format` and `fields`. Keep the existing keys unchanged.
7. Host tests for the validator (valid, blank 0xFF, bad CRC, bad length) and the contract.
8. Update the docs that say the setup hotspot is open.

## Check on a board

- With a block: joining needs the password; the captive portal and `/update` still work.
- Without a block: the hotspot is open.
- Report the hotspot BSSID against the base MAC (expected base + 1).
- OTA and rollback leave the block untouched. Older firmware ignores it and opens the hotspot.

## Report back to the jig side

The commit, the generated `contract/factory_data.json`, and one example block in hex with a test password. The jig starts its
side from those.

## Example block (test password `TestPass2345`, 36 bytes at offset 96)

```
4f48415001000c005465737450617373323334350000000000000000000000001cc81cdf
```

`tests/test_factory_contract.py` and `tests/cpp/test_ap_password.cpp` hold the firmware to it. Layout: `contract/factory_data.json`,
key `ap_password`. Boot log lines: `Setup hotspot: password from factory_data`, `Setup hotspot: open (no password block in
factory_data)`, or a warning that the block is invalid and the hotspot stays open.

## Firmware-side findings (2026-12-02, code reading before the implementation)

- The firmware reads only the first 96 bytes of `factory_data`; the production generator fills the rest of the sector with 0xFF.
- `get_ap()`, `set_password()`, `set_ap()` are public in ESPHome 2026.10.2, and a non-empty password selects WPA2.
  `openhvac_core` is set up (priority HARDWARE) before Wi-Fi, so also before a hotspot that starts during boot.
- The contract generator can express the layout as it is.
- ESPHome prints the hotspot password under the `wifi` tag when the hotspot starts (UART and API log subscribers). The brand
  diagnostic tag lists do not forward `wifi` to port 8888 or the boot capture; add a test that keeps it that way.
- A unit without USB depends on the label: first setup and recovery after a router change go through the hotspot.
- A leaked derivation secret exposes every unit's password (the hotspot address gives the MAC): protect and back it up like the
  signing key.
- A cable flash is needed to add the block to a unit: OTA does not write `factory_data`.
