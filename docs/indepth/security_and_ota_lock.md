# Module Specification: Security (OTA lock, diagnostic port, setup hotspot)

> `components/openhvac_core/modules/security/` and `modules/setup/setup_hotspot.*`, `modules/utils/setup_ap_name.h`.
> Tests: `test_ota_lock`, `test_ap_password`, `test_setup_ap_name`, `test_diag_link`. Chapter view: [`../05-security-and-setup.md`](../05-security-and-setup.md).

## 1. Domain

One rule governs both network doors of a unit: **nothing is served in the clear once the unit may have a key.** The key is the
API encryption key Home Assistant provisions at runtime; the core never stores a copy.

| Door | Port | Rule | Code |
| :--- | :--- | :--- | :--- |
| Native OTA | 3232 | Plain uploads accepted only while no API key is set | `OtaLock` (pure, `ota_lock.h`), `OtaLockGuard` (`security_glue.cpp`) |
| Diagnostic stream | 8888 | Nobody is served until the API server has loaded its saved key; plain without a key, Noise with it | `NoiseDiagSecurity` (`diag_noise_security.cpp`), `DiagLink` (telemetry) |
| Setup hotspot | 80 (AP) | WPA2 password per board, from the factory block | `apply_setup_ap_password()` |

## 2. The OTA lock

ESPHome offers encrypted OTA once a key exists but still accepts plain uploads. The only thing it refuses a plain client is a
password, which encrypted clients skip. So "locked" means: a random password nobody knows and nothing stores.

`OtaLock::update(key_known, has_key, fresh)` returns one of `NONE`, `OPEN` (clear the password) or `NEW_PASSWORD`:

- `lock = !key_known || has_key`. Until the API server has loaded its key the unit stays locked, because it may be keyed.
- A locked unit gets a fresh password only when `fresh` is set. The first one is drawn in `setup()`, before the radio feeds the hardware RNG, and replaced on the first loop tick (`OtaLockGuard::loop`), which runs every tick, also in Safe Recovery.
- Opening happens only for a unit that is known to have no key.

Consequence: a keyed unit is updated by an encrypted push (Home Assistant, `ha-linkerlabs/scripts/push_ota.py`) or through the hotspot page; a plain push is refused.

## 3. The diagnostic port

`NoiseDiagSecurity` reports the mode (plain or Noise) and creates a cipher that reuses ESPHome's own Noise handshake and the API server's key context. Details of the link and framing: [`diag_encryption_spec.md`](diag_encryption_spec.md).

## 4. The setup hotspot

- **When it starts:** ESPHome's `ap_timeout` (90 s) after the last time any router was connected; at once with no saved network; never with the radio disabled by holding BOOT for 500 ms at boot.
- **Name:** `compose_setup_ap_ssid(base, hostname, ...)` inserts the six upper-case hex digits of the hostname before ` Setup` and truncates the base to fit 32 bytes, keeping the suffix. `apply_setup_ap_name()` runs in `OpenHVACCore::setup()` before Wi-Fi setup and logs `Setup hotspot name: ...`.
- **Password:** written per board by the jig ([`hotspot_password_handoff.md`](hotspot_password_handoff.md)); applied by `apply_setup_ap_password()`.
- **Roaming:** a second router on the same network keeps `last_connected_` fresh, so the hotspot never starts. This is normal.
- **Open:** the suffix is upper case in the hotspot and lower case in the entity ID (kept by the owner, 2026-12-11). The actual broadcast of the new name has not been observed on air.

## 5. Not covered here

Identity signatures and factory data: [`hardware_identity_and_provisioning.md`](hardware_identity_and_provisioning.md), [`device_authenticity_v2.md`](device_authenticity_v2.md). Key reset through the captive portal: [`captive_portal.md`](captive_portal.md).
