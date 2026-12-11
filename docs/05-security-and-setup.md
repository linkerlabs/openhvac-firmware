# 5. Security and the setup hotspot

> **In one minute.** A new unit has no key and is open on the local network until it is adopted. Adoption gives it an API key;
> from then on the Native API, the OTA port and the diagnostic stream (TCP 8888) are encrypted with it. When a unit cannot reach
> any router for 90 s it opens a setup hotspot named `OpenHVAC <MAC6> Setup` so it can be rescued without a cable.

Specification: [`indepth/security_and_ota_lock.md`](indepth/security_and_ota_lock.md).

## Keys and encrypted channels

| Channel | Port | Protection |
| :--- | :--- | :--- |
| Native API | 6053 | Noise, with the key provisioned at runtime |
| OTA | 3232 | Noise with the same key once provisioned; the plain upload path is locked ([chapter 4](04-updates-and-rollback.md)) |
| Diagnostic stream | 8888 | plain on a unit without a key, Noise once it has one ([`indepth/diag_encryption_spec.md`](indepth/diag_encryption_spec.md)) |
| Setup hotspot page | 80 | the hotspot itself uses a per-board WPA2 password written at the factory ([`indepth/hotspot_password_handoff.md`](indepth/hotspot_password_handoff.md)) |

Key reset and the captive portal are in [`indepth/captive_portal.md`](indepth/captive_portal.md).

## The setup hotspot

- **Name.** ESPHome appends the MAC suffix (`name_add_mac_suffix` with a `friendly_name`), so each board is unique: `OpenHVAC 9363A8 Setup`. The name is composed in `modules/setup/setup_hotspot.cpp` from the hostname (`modules/utils/setup_ap_name.h`).
- **When it appears.** About 90 s after the unit loses **every** router, at once if it has no saved network, never with the radio disabled by the BOOT pin. A second router on the same network keeps the unit "connected", so no hotspot.
- **Open question.** The hotspot shows the suffix upper case while the entity ID uses lower case; kept as is by the owner.

## Identity and authenticity

Board identity is a signed factory block ([`indepth/hardware_identity_and_provisioning.md`](indepth/hardware_identity_and_provisioning.md)); the MAC-bound signature that marks genuine hardware is specified in [`indepth/device_authenticity_v2.md`](indepth/device_authenticity_v2.md). The firmware streams the signature and never verifies it; Home Assistant does.

## Design history

The reasoning behind the encryption work is in [`notes/encryption_spike_spec.md`](notes/encryption_spike_spec.md) and [`notes/diag_encryption_handoff.md`](notes/diag_encryption_handoff.md) (working notes, not current truth).

---

**Back:** [4. Updates and rollback](04-updates-and-rollback.md)  ·  **Next:** [6. The Home Assistant contract](06-home-assistant-contract.md)  ·  [Map](README.md)
