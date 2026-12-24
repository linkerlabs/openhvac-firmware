# Troubleshooting: symptom, cause, check

> Built from the specs and the bench work of 2026-12. Each row names the document that explains it.

| Symptom | Likely cause | Check |
| :--- | :--- | :--- |
| `climate` entity unavailable, rest of the unit online | **Safe Recovery**: three crash-class boots, the HVAC library is disabled | console `[OPENHVAC:RECOVERY] state=entered`; HA event `safe_recovery_entered` with `hvac_disabled`. Press the restart button, power cycle, or push a fixed image ([chapter 3](../03-boot-lifecycle-and-safe-recovery.md)) |
| Restart button did not free the unit | the library hangs again and the count restarts from zero | watch for three more crashes; push a fixed image |
| No setup hotspot after Wi-Fi was lost | a second router on the same network keeps the unit connected | the hotspot starts about 90 s after **all** routers are gone; erase the network or power the routers off to test ([chapter 5](../05-security-and-setup.md)) |
| Plain OTA push refused | the unit has an API key; plain uploads are locked | push encrypted (`ha-linkerlabs/scripts/push_ota.py` with the key) or use the hotspot page ([`../indepth/security_and_ota_lock.md`](../indepth/security_and_ota_lock.md)) |
| Unit locked out: key lost, no router change possible | the key is only in Home Assistant's backup | restore the HA backup, or reach the unit through the hotspot (key reset in [`../indepth/captive_portal.md`](../indepth/captive_portal.md)) |
| New image reverted by itself | it failed a probation gate or reset before the seal | `[OPENHVAC:ROLLBACK]` and the `ota_rollback` event; gates in [`../indepth/system_lifecycle_and_ota.md`](../indepth/system_lifecycle_and_ota.md) |
| Image stays on probation for 5 minutes | no Wi-Fi proof: the Wi-Fi gate extends the trial to 300 s | `trial_extended` event; check the router and credentials |
| Wi-Fi signal very weak (about -90 dBm) while a closer access point of the same SSID exists | the unit joined the far AP and ESP32 does not roam freely; older images used `fast_connect`, which keeps the last AP | current images scan at every connect and roam to an AP that is 10 dB better (3 checks, 5 minutes apart); restart the unit to force a scan; details in [`../indepth/system_lifecycle_and_ota.md`](../indepth/system_lifecycle_and_ota.md) (section 3.6, "Access point choice and roaming") |
| "Turn on" starts the wrong mode (heat in summer) | Home Assistant does not know the last mode of an ESPHome climate | set the mode instead of turning on ([L2](../reference/known_limitations.md#l2-turn-on-does-not-bring-back-the-last-mode)) |
| Mitsubishi starts in auto and switches off after a few seconds | seen on multi-zone units, also with the original remote | start in heat or cool, then change to auto ([L3](../reference/known_limitations.md#l3-some-mitsubishi-units-switch-themselves-off-after-auto)) |
| Home network not in the setup page's list, or refused | 5 GHz only, or security older than WPA2 | enable 2.4 GHz with WPA2 ([L6](../reference/known_limitations.md#l6-wi-fi-networks-the-unit-cannot-join)) |
| Diagnostic port 8888 shows garbage | the unit has a key; the stream is Noise | use `build.py --sniff` with `--key-env` ([`../indepth/diag_encryption_spec.md`](../indepth/diag_encryption_spec.md)) |
| Unit not found at its old IP (bench) | DHCP gave it a new address (the bench board moved from `.175` to `.206`) | read `WIFI_ONLINE ip=` in the console; use the mDNS name |
| Build fails in a guard | a change removed OTA, the hotspot, the NVS partition or a watchdog setting | the message says what, why and how ([`../indepth/build_guards.md`](../indepth/build_guards.md)) |
| `check_docs.py` reports a path or orphan | a doc names a file that moved, or is not linked from `docs/README.md` | fix the link; paths into other repositories carry the repository name |

## What the status LED means

| LED | Meaning |
| :--- | :--- |
| Slow flash: half a second on, half a second off | Waiting for Wi-Fi: searching, connecting, reconnecting, or the setup hotspot is waiting for you |
| Short flash every 3 seconds (extra tiny winks are data from the AC) | Connected and healthy |
| Two quick pulses every second | New firmware on probation after an update |
| Three very quick pulses every second | Problem on the HVAC bus |
| One short pulse every second | Hardware fault: the supply voltage is out of range |
| Fast blink, about four times a second | A component reported an error, for example Safe Recovery. While connected it can mix with the patterns above |
| Slower blink, about every second and a half, during an update | ESPHome is busy or warning, for example receiving a firmware upload |
| Off | No power, or the unit has no valid board identity and drives no LED |

The first match wins inside the unit: without Wi-Fi the slow flash hides the hardware and bus fault patterns.

## What is not in this list yet

The banner and health fields are in [`../reference/console_reference.md`](../reference/console_reference.md) and the memory numbers in [`../reference/resource_budget.md`](../reference/resource_budget.md). Still missing: per-module RAM in one table.
