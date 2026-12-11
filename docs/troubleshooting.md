# Troubleshooting: symptom, cause, check

> Built from the specs and the bench work of 2026-12. Each row names the document that explains it.

| Symptom | Likely cause | Check |
| :--- | :--- | :--- |
| `climate` entity unavailable, rest of the unit online | **Safe Recovery**: three crash-class boots, the HVAC library is disabled | console `[OPENHVAC:RECOVERY] state=entered`; HA event `safe_recovery_entered` with `hvac_disabled`. Press the restart button, power cycle, or push a fixed image ([chapter 3](03-boot-lifecycle-and-safe-recovery.md)) |
| Restart button did not free the unit | the library hangs again and the count restarts from zero | watch for three more crashes; push a fixed image |
| No setup hotspot after Wi-Fi was lost | a second router on the same network keeps the unit connected | the hotspot starts about 90 s after **all** routers are gone; erase the network or power the routers off to test ([chapter 5](05-security-and-setup.md)) |
| Plain OTA push refused | the unit has an API key; plain uploads are locked | push encrypted (`ha-linkerlabs/scripts/push_ota.py` with the key) or use the hotspot page ([`indepth/security_and_ota_lock.md`](indepth/security_and_ota_lock.md)) |
| Unit locked out: key lost, no router change possible | the key is only in Home Assistant's backup | restore the HA backup, or reach the unit through the hotspot (key reset in [`indepth/captive_portal.md`](indepth/captive_portal.md)) |
| New image reverted by itself | it failed a probation gate or reset before the seal | `[OPENHVAC:ROLLBACK]` and the `ota_rollback` event; gates in [`indepth/system_lifecycle_and_ota.md`](indepth/system_lifecycle_and_ota.md) |
| Image stays on probation for 5 minutes | no Wi-Fi proof: the Wi-Fi gate extends the trial to 300 s | `trial_extended` event; check the router and credentials |
| Diagnostic port 8888 shows garbage | the unit has a key; the stream is Noise | use `build.py --sniff` with `--key-env` ([`indepth/diag_encryption_spec.md`](indepth/diag_encryption_spec.md)) |
| Unit not found at its old IP (bench) | DHCP gave it a new address (the bench board moved from `.175` to `.206`) | read `WIFI_ONLINE ip=` in the console; use the mDNS name |
| Jig tools fail with `PermissionError` on COM ports | the jig GUI holds the ports | close `jig_host.ui.app` first ([`fault_bench_runbook.md`](fault_bench_runbook.md)) |
| Build fails in a guard | a change removed OTA, the hotspot, the NVS partition or a watchdog setting | the message says what, why and how ([`indepth/build_guards.md`](indepth/build_guards.md)) |
| `check_docs.py` reports a path or orphan | a doc names a file that moved, or is not linked from `docs/README.md` | fix the link; paths into other repositories carry the repository name |

## What is not in this list yet

A field-by-field console output reference (banner, health block, `[OPENHVAC:...]` markers; today the token table is in [`indepth/telemetry_and_diagnostics.md`](indepth/telemetry_and_diagnostics.md)) and a consolidated resource budget (flash, DRAM, IRAM, stack per task; today per spec §4 and `dist/<brand>/memory_map.txt`).
