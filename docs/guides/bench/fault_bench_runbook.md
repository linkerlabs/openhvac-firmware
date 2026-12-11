# Fault bench runbook: HVAC-library fault images on the bench board

How to put a fault image on the bench board through the jig, watch it, and put the board back. Used by the fail-safe work
(`checkpoint_safe.md`, test table in its section 5). **Status: first run 2026-12-11 (flash and capture of `hvac_hang_early` work); steps marked UNTESTED have not been done yet.**
Update this page from what really happens.

## 0. Rules (read first)
1. **Ask the owner before every flash, power cut or HA restart.** The bench board is real and shares the live Home Assistant.
2. One process per jig port: close the NiceGUI workstation and esptool first.
3. Never write `factory_data` (0x3FF000) and never `erase_flash`. The flash route below does neither.
4. No secrets in files or on command lines: the HA token lives in the user env var `OPENHVAC_BENCH_HA_TOKEN`; the board's API key is read from HA by the bench.
5. Fault images are built **only for Hisense** (the board's brand), so no brand switch happens. They stay in `dist/hisense/test_suite/`; never copy them to `dist/hisense/` and never release them.
6. Do not run `ota_bench.py run ...` for these tests: its cases judge rollback and some restart the live HA.

## 1. The bench facts
| What | Value |
| :--- | :--- |
| Board | MAC `88:f1:55:93:63:a8`, IP `192.168.3.175`, HA service prefix `openhvac_9363a8`, keyed in HA |
| Jig ports | COM6 = target console and flasher (CDC0), COM7 = jig CLI (CDC1), COM5 = jig telemetry (CDC2) |
| Jig repo | `openhvac-factory-jig`; run its tools with `host\.venv\Scripts\python.exe` (not a root `.venv`) |
| Skills to read | jig repo `.claude/skills/ota-bench/SKILL.md` and `.claude/skills/jig-firmware-debugger/SKILL.md`; runbook `doc/21_OTA_BENCH_RUNBOOK.md` |

## 2. Before anything: check (read only)
```
cd openhvac-factory-jig
host\.venv\Scripts\python.exe scripts\ota_bench.py check
```
The last line must be `RESULT {"failed": [], "status": "READY"}`. Otherwise stop and fix that first.

## 3. Build the images (Docker must run)
```
cd openhvac-production
python build_production.py -b hisense --fault hvac_hang_early -y
```
Profiles: `hvac_hang_early`, `hvac_hang_late`, `hvac_hang_timer`, `hvac_hang_periodic`, `hvac_control_probe` (what each does: `checkpoint_safe.md` section 4).
Two outputs matter:
- **OTA image** (for an upload): `openhvac-firmware/dist/hisense/test_suite/openhvac-hisense-<version>-fault_<profile>.ota.bin`.
- **Factory image** (for a serial flash): `openhvac-firmware/.build/configs/.esphome/build/openhvac-hisense-fault-<profile-with-dashes>/build/firmware.factory.bin`
  (for example `...-fault-hvac-hang-early/...`). Production does not copy it to `dist/`; use the path as it is.
The build is marked UNOFFICIAL while the firmware tree is dirty. That is fine for these tests.

## 4. Choose the way in: serial flash or OTA
| Image | Way in | Why |
| :--- | :--- | :--- |
| `hvac_hang_early`, `hvac_hang_timer` | **serial flash** | they hang at 5 s, inside the 30 s trial, so an OTA would be rolled back and never committed |
| `hvac_hang_late`, `hvac_hang_periodic`, `hvac_control_probe` | OTA or serial flash | they live past the trial commit (30 s) and commit first; serial flash is the safe default |

### 4a. Serial flash, then power on and capture (Wi-Fi and API key stay on the board)
**The flash leaves the rail OFF**, and `ota_bench.py record` never powers the board (a first attempt recorded 6 minutes of an unpowered board). So `flash_image.py` also powers the rail on
and reads the console (CDC0) for `--capture-s` seconds into `--log` (`[+seconds] line`), then switches the rail OFF. Leave out `--image` to capture without flashing.
```
cd openhvac-factory-jig
host\.venv\Scripts\python.exe ..\openhvac-firmware\docs\guides\bench\tools\flash_image.py ^
  --image <path to firmware.factory.bin> --protocol HISENSE --capture-s 360 --log <out>.log
```
It uses the jig's one authoritative flash pipeline (`FLASH_ONLY`, `preserve_nvs`): the board's NVS (Wi-Fi, key) is read into RAM, the image is written at 0x0, otadata is wiped so the new image boots first and is **committed** (not a trial).
Output: `FLASH ok=True ... wifi_nvs_bytes=<n>` (20480 on the bench board; 0 would mean there was nothing to preserve, then the board has no Wi-Fi: use section 7), then `CAPTURE ... lines=<n>`. Tested 2026-12-11.

### 4b. OTA (only the late or probe images)
Use the HA integration's uploader from `ha-linkerlabs` (`python scripts\push_ota.py <ip> <ota.bin>`; encrypted, key from HA). The trial commits at 30 s with Wi-Fi. UNTESTED for these images.

## 5. Watch it (the script's console log; `record` only adds HA and TCP evidence)
`record` needs the rail already ON and never powers it, so do not start it right after a flash. For these tests the console log written by `flash_image.py` (4a) is the main evidence.
```
cd openhvac-factory-jig
host\.venv\Scripts\python.exe scripts\ota_bench.py record --label <test id> --minutes <n>
```
It writes `records\ota_bench\<UTC>_record_<label>\`. Read, in this order:
1. `uart_console.log`: the evidence (section 6). Search it for `[FAULT_HVAC]`, `RECOVERY`, `[OPENHVAC:PREV]`, `[OPENHVAC:BOOT]`, `reset`.
2. `digest.txt`: boots, tokens, HA events, final state. `ha_events.jsonl`: what HA received.
3. `jig_power.jsonl`: rail and current (a hang loop must not look like a power fault).
A bare `rail on` is dropped by the jig watchdog when nothing reads CDC0; `record` reads it, so use `record` for anything longer than a few seconds.
**Acting while `record` runs** (restart, power cut, HA command) is UNTESTED: the jig ports are single-process. Plan: do HA-side actions (restart button, climate command) from a second shell with the HA token; do the power cycle only between recordings, with `ota_bench.py rail off` then `rail on`.

## 6. What to look for (evidence)
| Evidence | Meaning |
| :--- | :--- |
| `[FAULT_HVAC] alive ... loop=N` every 10 s | ESPHome is calling the fault climate |
| `[FAULT_HVAC] loop hang` then a reset | the hang fired; the task watchdog (5 s) ended it |
| `[OPENHVAC:PREV] ended=crash ... rst=...` after each reset | the previous boot ended in a watchdog or panic (counts toward recovery) |
| Boot banner "Unstable boot count" and the `RECOVERY state=entered` token | Safe Recovery reached |
| ESPHome line `... was marked as failed` | `mark_failed()` worked (after the fix) |
| **no** `[FAULT_HVAC]` line for minutes while the unit stays up | the library is not called (after the fix) |
| `[FAULT_HVAC] control ... control=N` after an HA command | the library's `control()` ran on a disabled climate |

What each test should show, before and after the fix: `checkpoint_safe.md` section 5, step 7 (T1 to T9). Before any fix is built, run only **1b** (baseline): `hvac_hang_early`, `hvac_hang_late`, `hvac_control_probe`, about 10 minutes each, and write the observed behaviour into `checkpoint_safe.md`.

## 7. Put the board back
```
cd openhvac-factory-jig
host\.venv\Scripts\python.exe scripts\ota_bench.py recover
```
Serial-reflashes the official `dist/hisense` factory image (Wi-Fi preserved), waits for BOOT and Wi-Fi. Then run `check` (section 2) and confirm HA shows the unit online and keyed. If HA asks to re-confirm encryption, tell the owner; do not clear keys yourself. If the unit has no Wi-Fi after a flash, `recover` is the same route; if that also fails, stop and ask.

## 8. Open points (resolve at the first run, then edit this page)
- ~~Does the flash keep the API key?~~ Yes: after `recover`, the diagnostics port answered encrypted with the key from HA (2026-12-11). Note `recover` restores the bench's baseline A (Mitsubishi), not whatever ran before.
- How to press the unit's restart button in HA from a script (entity id not recorded here yet).
- **HA commands: find the bench board's own entity first.** The shared HA has other boards' climates, some live. Use the template API: `{{ device_attr(device_id('<entity>'),'connections') }}` and send only to the entity whose MAC is `88:f1:55:93:63:a8` (today `climate.hallway_hisense_openhvac_hisense_openhvac`). Tested for `climate.set_hvac_mode` and `climate.set_temperature`.
- ~~Power cycle during a recording~~ Done: `flash_image.py --capture-s N --power-cycle-at S` switches the rail off 5 s and on again inside the same capture (T7, 2026-12-11). Press the restart button of the bench board from HA: `button.hallway_hisense_openhvac_restart_controller`.
- Encrypted OTA push in recovery works (T4): `ha-linkerlabs/scripts/push_ota.py <ip> <ota.bin>` with the key from HA in the child's environment only (`OPENHVAC_OTA_NOISE_PSK`).
- Whether the helper script should live in the jig repo (`scripts\flash_image.py`): it needs the jig's venv; the owner decides.
