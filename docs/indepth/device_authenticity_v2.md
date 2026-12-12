# Device Authenticity (MAC-bound factory signature)

> **Note (2026-12-12):** the `factory_data_generator.py` named below was removed from production. Unsigned DIY blocks now come from
> `toolchain/factory_data.py` (`build.py --factory-data`); signed blocks come from the factory jig.

Status: **specified 2026-11-27; firmware side (section 4) implemented 2026-11-29 as WP-ID-1c.** Canonical definition shared by three repos:
- Jig (signs): `openhvac-factory-jig/doc/17_DEVICE_AUTHENTICITY_V2_JIG_HANDOFF.md`
- Firmware (streams, never verifies): this document, §4
- Home Assistant (verifies): `ha-linkerlabs/docs/device_authenticity_v2_ha_handoff.md`

## 1. Goal (owner's definition)
Prove that a board came from the LinkerLabs shop. The jig signs the device identity together with the device's MAC with
the shop's private key; the firmware streams the signed block; **Home Assistant verifies with the public key.** The device
itself never verifies. It is an authenticity label, not a lock: unverified boards keep working.
Accepted limit: someone who modifies the open-source firmware to report a fake MAC can clone a block. The goal is to
defeat copying, not a determined attacker.
**One scheme, no legacy, no fallback.** There are no devices in the field. Bench boards are re-provisioned on the jig
(full chip, §5); no over-the-air identity writing exists or will be added.

## 2. Findings (audit 2026-11-27)
1. **The MAC is not signed.** The jig's production path (`ui/components/sequencer/steps/auth_steps.py` →
   `Signer.sign_factory_sector`) signs `payload_bytes` = the 32-byte header+body only. `device_mac` is accepted but never
   enters the signed bytes (the block has no MAC field).
2. **Signatures are identical across boards.** Ed25519 is deterministic; same batch/config → same signature. Two
   different boards (MAC …92:c2:d4 and …93:73:90) both report `auth_sig: 278a5dd51a5655c1`. Any factory_data sector can be
   copied to any ESP32.
3. **The firmware streams too little to verify.** `auth_sig` in static telemetry is a 16-hex prefix (cut to stay under
   the 640-byte static payload). A verifier needs the full 64-byte signature and the 32 signed bytes.
4. **Nobody verifies.** HA has no Ed25519 code; `_has_openhvac_signature()` is a name match. Firmware
   `identity_status: signed` only means "64 non-zero signature bytes are present".
5. **Unsigned dev blocks look signed.** `openhvac-production: openhvac_production/factory_data_generator.py` wrote `sha512(payload)` as the
   "signature" when no real signature was given, so `identity_status` reported `signed` for unsigned dev boards. Fixed in
   WP-ID-1c: the generator writes 64 zero bytes.

## 3. Format (canonical)
- On-flash block **unchanged**: 96 bytes = header (8) + body (24) + signature (64) at the start of the `factory_data`
  partition (0x3FF000). `magic = 0x43415648`, **`struct_version = 1` (unchanged)**, `payload_len = 32`.
  No version bump: only the signature input changes, and the device never verifies, so firmware compatibility is untouched.
- **Signed message (53 bytes):** `b"OHVC-DEV-ID-MAC" (15 ASCII bytes, no NUL) || block[0:32] || mac[6]`
  - The prefix is a **fixed constant**, byte-identical in the jig and in HA. It is never per device or configurable; it
    only marks what the signature is for (domain separation), so it can never be confused with another signature.
  - `block[0:32]` = header + body exactly as stored (little-endian fields, as today).
  - `mac` = the chip's factory base MAC from eFuse (`esp_efuse_mac_get_default`), 6 bytes in printed order
    (`88:F1:55:93:73:90` → `88 F1 55 93 73 90`).
- **Algorithm:** Ed25519 (RFC 8032), signature = 64 bytes.
- **Key selection:** `body.key_id` selects the public key. `key_id 0` = LinkerLabs Production Root Key v1. Public keys are
  published (hex) in the HA integration and the jig; the private key never leaves the jig's KeyStore.

## 4. Firmware tasks (done in WP-ID-1c, 2026-11-29; device never verifies)
1. **New telemetry subpath `identity`** (outside the 640-byte `static` slice; also in `device_boot`):
   - `id_block`: the full 96-byte block as lowercase hex (192 chars), absent when there is no factory block
   - `key_id`: integer
   - `mac`: base MAC from eFuse as `AA:BB:CC:DD:EE:FF` (exactly what is signed)
   - `id_source`: same meaning as `identity_source` (eFuse / factory_data)
   Plus the display strings `board_name`, `board_rev`, `hw_sku_name`, `identity_status`, `identity_source_name`. In
   `contract/ha_contract.json` (contract_version stays 2). The existing `auth_sig` prefix stays in `static` (display only).
   Size: about 394 B serialised of the 640 B limit (`tests/cpp/test_wp_id1c.cpp` asserts the exact length).
2. **Honest local status:** `identity_status` `signed` means "a signature field is present", documented as *not
   verified*; the banner already says "not verified on device".
3. **Generator fix (reduced by owner decision 2026-11-29):** `openhvac-production: openhvac_production/factory_data_generator.py` writes 64 zero bytes
   when unsigned (never a SHA-512 digest) and copies a given 64-byte signature unchanged. **This repository contains no
   Ed25519 and no signing path**: signing the 53-byte MAC-bound message is the jig's job (jig repo, `cryptography` package).
4. Docs: `hardware_identity_and_provisioning.md` (format, who verifies), `ha_interface_reference.md` (`identity`
   subpath), register rows in `architecture_audit_status.md`.

## 5. Bench boards
Bench boards carry payload-only signatures. They go back on the jig for a **full-chip provisioning** (firmware +
`factory_data` with the MAC-bound signature), exactly like a new board. They lose Wi-Fi credentials and firmware history
and come up as `first_install`. No special path, no OTA identity writing.

## 6. Rollout
No ordering constraint: the firmware does not verify and the on-flash layout is unchanged. Suggested sequence: firmware
`identity` subpath → HA verification → jig MAC-bound signing → re-provision bench boards → HA shows
"Authentic LinkerLabs hardware".
