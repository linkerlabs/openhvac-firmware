# Device Authenticity (MAC-bound factory signature)

> Canonical definition shared across repositories: factory tooling signs, the firmware streams and never verifies, Home Assistant
> verifies. An unsigned or unverified board keeps working.

## 1. Goal

Prove that a board came from the LinkerLabs shop. The factory signs the device identity together with the device's MAC with the
shop's private key, so a `factory_data` sector copied to another ESP32 does not verify. It is an authenticity label, not a
lock: someone who modifies the open-source firmware to report a false MAC can still clone a block.

## 2. Format (canonical)
- On-flash block: 96 bytes = header (8) + body (24) + signature (64) at the start of the `factory_data`
  partition (0x3FF000). `magic = 0x43415648`, `struct_version = 2`, `payload_len = 32`. Bytes 28-31
  are a CRC-32 of bytes 0-27, so the signature covers the CRC too.
- **Signed message (53 bytes):** `b"OHVC-DEV-ID-MAC" (15 ASCII bytes, no NUL) || block[0:32] || mac[6]`
  - The prefix is a **fixed constant**, byte-identical in the factory tooling and in HA. It is never per device or configurable; it
    only marks what the signature is for (domain separation), so it can never be confused with another signature.
  - `block[0:32]` = header + body exactly as stored (little-endian fields).
  - `mac` = the chip's factory base MAC from eFuse (`esp_efuse_mac_get_default`), 6 bytes in printed order
    (`88:F1:55:93:73:90` → `88 F1 55 93 73 90`).
- **Algorithm:** Ed25519 (RFC 8032), signature = 64 bytes.
- **Key selection:** `body.key_id` selects the public key. `key_id 0` = LinkerLabs Production Root Key v1. Public keys are
  published (hex) in the HA integration and the factory tooling; the private key never leaves the factory key store.
- A known-answer example, signed with a public test key, is in `contract/factory_data.json` (`signature.example`).

## 3. What the firmware does

- Streams `id_block` (the 96-byte block as 192 hex characters, absent without one), `key_id`, `mac` and `id_source` in
  `device_boot` and in the `identity` telemetry subpath.
- `identity_status: signed` means only that a signature field is present, never that it was verified.
- Contains no Ed25519 and no signing path. `build.py --factory-data` writes 64 zero bytes as the signature.

A board signed without the MAC goes back to the factory for full-chip provisioning; there is no over-the-air identity writing.
