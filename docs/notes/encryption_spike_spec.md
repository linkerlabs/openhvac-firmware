# Spike Specification: encryption and authentication

> **Status (2026-12-02): stage 1 passed (section 10). Stages 2 and 3 (without the key reset) were then built directly on `main` by owner decision and partly checked on the board (sections 11 and 12).**
> **Stages 0 and 2 to 4 are not run; the OTA lock, port 80 change and key reset are not built.** Other ESPHome and Home Assistant
> behaviour here comes from reading their source (ESPHome 2026.10.2, HA 2026.11.0). The design agreed so far is in `checkpoint.md`
> section 8. The code of this spike is **throwaway**: it answers questions, it is not merged.

## 1. Goal

Answer, on the bench board, whether the agreed design works:

1. A keyed dongle refuses every unauthenticated firmware upload, with no gap at boot.
2. Home Assistant's key can protect the API and OTA 3232.
3. Nothing listens on the home network that gives control without the key (diagnostics 8888 stays plain and read-only, section 3.5).
4. A dongle can always be recovered.
5. The update trial still passes with encryption running.

**Not in this spike:** writing `ha-linkerlabs` changes (`ha-linkerlabs/docs/encryption_handoff.md`; built there, uncommitted, not
deployed), Noise on 8888 (later), the reset button's final UI, firmware signing, a hotspot password, release or migration work.
Users start directly on encrypted firmware (minimum HA 2026.10.0): no unkeyed release goes into users' hands, and `0.1.0-rc.1` is
not given to testers.

## 2. Rules

- Work in a git worktree on a branch named `spike/encryption`. No commit to `main`, no push, no release, no version bump.
- Only the bench board. The owner agrees before each of these: flashing it, keying it in the **live** Home Assistant, restarting HA.
- The key is never printed, logged, committed or put on a command line. Scripts read it from an environment variable.
- Before any build, copy `dist/` aside. The production tool stages a linked-worktree build into the main checkout's `dist/` by
  design ("Linked worktree detected"; `checkpoint.md` section 8). Check where every image lands.

## 3. Changes on the spike branch

### 3.1 YAML (`yaml/services/common.yaml`)

| Change | Why |
| :--- | :--- |
| `api:` gets `encryption:` with no key | HA creates and sends the key |
| `ota` platform `esphome` gets an `id` and `password: ""` | compiles the password path, so a password can be set at run time |
| `ota` platform `web_server` stays | the setup hotspot uploads through it |
| `web_server:` block removed | no ESPHome web page, no entity controls, no log stream |

Removing `web_server:` **alone is not enough and would be unsafe**: see 3.3. Stage 1 made the first change only; the OTA password
belongs to stage 2 and the `web_server:` removal to stage 3.

**Needed with `api: encryption:`:** the crypto library it pulls in passes a global `-DCONFIGURED`, which breaks the compile of
`SetupState::CONFIGURED`. The spike branch renames it to `SET_UP` (wire string unchanged); the real firmware needs the same.

### 3.2 OTA lock (new, small, in `openhvac_core`)

- **Start locked:** in `setup()`, set a random password (32 bytes from `esp_random()`, hex) before the OTA server can accept.
- On every loop tick, including in Safe Recovery: read `api::global_api_server->get_noise_ctx().has_psk()`.
  - API server loaded and **no key**: `set_auth_password("")` (open, as today).
  - **Key present**: keep or set a random password.
- Act only on a change. Log one line per change, never the password.
- Never write the password to flash.

### 3.3 Port 80 (`components/captive_portal`)

Our copy of the portal starts the web server at boot and keeps it running on the home network (`CaptivePortal::setup()` calls
`base_->init()`; `end()` deliberately keeps it). Without the `web_server:` block, `/update` would then accept uploads from the home
network, because the define that limits it to the hotspot is only set by `web_server: ota: false`.

**Owner's rule (2026-12-02):** port 80 is the fallback and nothing else. It opens with the setup hotspot and is closed
afterwards, whether the unit is keyed or not.

**Spike change:** behave like upstream ESPHome. Remove the `init()` in `setup()`, and call `base_->deinit()` in `end()`.
Result: port 80 listens **only while the setup hotspot is active**.

Fallback if that fails: keep `web_server:` with `ota: false`. Upload is then limited to the hotspot, but the web page, its controls
and our station-mode routes stay open on the home network.

### 3.4 What was already checked

A scratch copy of the Mitsubishi configuration with `api: encryption:`, `password: ""` and **no** `web_server:` block passes
`esphome config` (ESPHome 2026.10.2). `captive_portal` stays valid without `web_server`. That combination is not compiled or run;
only `api: encryption:` alone was (section 10).

### 3.5 Diagnostics 8888 (`modules/telemetry/diag_server.*`)

**Replaced on 2026-12-03: a keyed unit encrypts 8888 (`diag_encryption_spec.md`).** The decision of this spike was:
**no change, 8888 stays plain for now, also on keyed dongles** (owner, 2026-12-02, for simplicity). Accepted: anyone on the LAN can
still read the diagnostics (read-only).

**8888 Noise: later, not in this spike.** Ideas for then, not agreed: the API server's Noise context with an own prologue, ESPHome's
framing, nothing sent before authentication, plain while unkeyed, client dropped on a key change (`encryption_handoff.md` section 6).

### 3.6 Key reset on the hotspot (minimum for the spike)

`POST /resetkey`, accepted **only** while the portal is active, clears the stored API key. No styling. It is decided in
`portal_logic.h`, so it can be host-tested.

**Built 2026-12-03** with a page control and a hotspot-origin check: `captive_portal.md`. R3 to R5 not run yet.

## 4. Stages

| Stage | Content | Tests | State (2026-12-02) |
| :--- | :--- | :--- | :--- |
| 0 | Cable recovery proof (below) | | SKIPPED by the owner for stage 1; doing it before stage 2 is recommended, not agreed |
| 1 | `api: encryption:` only | K1 to K4, L3, L4 | DONE, PASS (section 10) |
| 2 | OTA lock: **go/no-go** | L1 to L8 | on `main`; L1 to L5 checked, L6 to L8 not run (section 11) |
| 3 | Port 80 fallback only, plus key reset | W1 to W8, R4, R5 | port 80 change on `main`, W1 checked; W2 to W8 not run; key reset not built |
| 4 | Memory, timing, repeated updates, soak; HA deploy and panel install | H1 to H6 | not run |

R1 to R3, R6 and R7 are not assigned to a stage yet.

### Stage 0: prove the way back

1. Keep a copy of a released `0.1.0-rc.1` Mitsubishi `factory.bin` and `ota.bin` outside `dist/`.
2. Confirm the jig is connected and the bench `recover` command runs: a serial factory reflash that **preserves Wi-Fi**.
3. Run it once on the current image and see the board return.

**Know this:** `recover` keeps the NVS region, so a stored key survives it. Flashing an unencrypted image still opens the unit,
because that image ignores the key. To erase the key afterwards, call `factory_reset` with scope `full`, or erase the whole flash.
`recover` takes its factory image from `dist/`: check that it holds an unencrypted one.

## 5. Test plan

Uploads use `ha-linkerlabs/scripts/push_ota.py` (it now speaks Noise, uncommitted there; stage 1 used it for the encrypted
upload) or ESPHome's own uploader (`esphome.espota2` in Docker).

### 5.1 Build and key

| ID | Test | Pass |
| :--- | :--- | :--- |
| K1 | Build the spike image | builds; size fits the OTA slot (0x1F0000); flash and static RAM growth recorded |
| K2 | Upload it over plain OTA onto an unkeyed `rc.1` unit | accepted; trial commits |
| K3 | HA connects | HA creates and sends the key with no user action; the entry holds it |
| K4 | Reboot, then power cycle | still keyed |

### 5.2 OTA lock (main item)

| ID | Test | Pass |
| :--- | :--- | :--- |
| L1 | Plain upload to the keyed unit, `push_ota.py --plain` | refused (expected: error `0x82`); nothing written; unit keeps running |
| L2 | Plain upload with a client that offers SHA256 and a guessed or empty password | refused |
| L3 | Encrypted upload with the right key | accepted; trial commits |
| L4 | Encrypted upload with a wrong key | refused |
| L5 | **Boot window:** hammer port 3232 with plain uploads from power-on until 60 s, 20 boots | not one plain upload accepted |
| L6 | **Key set while running:** unkeyed unit, HA keys it, plain upload immediately after, no reboot | refused |
| L7 | Unkeyed unit | plain upload accepted, as today |
| L8 | Same as L1 and L3 while in Safe Recovery (fault image built from the spike tree) | plain refused, encrypted accepted |

### 5.3 Port 80

| ID | Test | Pass |
| :--- | :--- | :--- |
| W1 | On the home network, connect to port 80 | nothing listens: no page, no `/config.json`, no `/wifisave`, no `/update`, no `/events` |
| W2 | Make Wi-Fi unavailable | hotspot appears; setup page, scan list and saving credentials work |
| W3 | Upload an image through the hotspot with the router off | accepted; trial commits (`router_absent`) |
| W4 | Same after changing the router password | commits (`credentials_changed`) |
| W5 | Wi-Fi returns | hotspot ends; port 80 closes again |
| W6 | Hotspot after a second and third outage without a reboot | works each time (server restarts after `deinit()`) |
| W7 | Hotspot and upload while in Safe Recovery | works |
| W8 | The Wi-Fi gate cases of the bench (D) | same verdicts as today |

### 5.4 Diagnostics 8888

| ID | Test | Pass |
| :--- | :--- | :--- |
| D1 | Plain client, unkeyed and keyed | plain stream, as today |
| D2 to D6 | Noise on 8888 (plain refused, right and wrong key, session protection, connection stress) | later, not in this spike (section 3.5) |

### 5.5 Health and trial

Record these with the API connected, a (plain) diagnostics client streaming and, separately, during an encrypted upload.

| ID | Measure | Pass |
| :--- | :--- | :--- |
| H1 | Minimum free heap and largest free block | above the trial gates (25,600 B and 16,384 B) with clear margin |
| H2 | Main loop stack headroom during handshakes | above 1,024 B |
| H3 | Longest loop stall: API handshake, OTA handshake | the trial's scheduler and loop checks still pass; values recorded and compared with today's |
| H4 | HA connects during a trial, 10 updates in a row | 10 commits, no gate failure caused by a handshake |
| H5 | Encrypted upload time against plain | recorded |
| H6 | 12 h soak with a diagnostics client connected | no reboot, no steady heap loss |

### 5.6 Losing and resetting the key

| ID | Test | Pass |
| :--- | :--- | :--- |
| R1 | `factory_reset` `full` on a keyed unit, set Wi-Fi up again | unit unkeyed; HA asks one confirmation and re-sends its stored key. Record the exact screens |
| R2 | Remove the HA device while online, add it again | key cleared and set up again |
| R3 | HA entry and stored key gone, unit still keyed | HA asks for a key (the lockout) |
| R4 | From R3: router off, `POST /resetkey` on the hotspot, router on | HA keys the unit again; Wi-Fi and HVAC settings kept |
| R5 | `POST /resetkey` from the home network | not reachable |
| R6 | Update from spike to spike image, switch brand, roll back | key kept |
| R7 | Roll back to `rc.1` | unit works unencrypted; record what HA asks |

## 6. Stop rules

Stop and discuss before going on if:

- L1, L2, L5 or L6 fails: the lock does not hold. Options are then a copied OTA component, or waiting for ESPHome.
- H1 to H4 fail: encryption endangers the update trial.
- The board cannot be recovered with the jig.
- W2 or W3 fails with the portal change and also with the `web_server: ota: false` fallback.

## 7. Cleanup

1. Flash the released image back (OTA, or `recover`).
2. Erase the key (`factory_reset` `full` over the API, or a full flash erase) and remove or re-confirm the HA entry.
3. Restore `dist/` from the copy and check the hashes.
4. Delete the worktree and branch after the report.

## 8. Deliverables

- A results table with every ID: PASS, FAIL or NOT RUN, with the evidence.
- Measured flash, RAM, heap, stack, stall and upload figures.
- Corrections to `ha-linkerlabs/docs/encryption_handoff.md` and to `checkpoint.md` section 8.
- A recommendation: build as designed, build with changes, or drop.

## 9. What changes for users if the design is built

- No web page on the home network, so no changing Wi-Fi from the browser there. Wi-Fi is changed on the setup hotspot.
- No control or restart from a browser; control goes through Home Assistant.
- Without Home Assistant, a keyed unit can only be controlled or updated through the hotspot or with its key.
- Diagnostics 8888 stays readable by anyone on the LAN (for now).
- `docs/indepth/captive_portal.md` (it documents the station-mode page on purpose) and `docs/reference/firmware.md` need updating.

## 10. Results: stage 1 (2026-12-02)

Bench board, Mitsubishi, worktree branch `spike/encryption` at `761effd` (uncommitted), unofficial image sha `24942b34`; the board
was on `0.1.0-rc.1`. Unit tests there: 472 C++ and 147 Python pass.

| ID | Result | Evidence |
| :--- | :--- | :--- |
| K1 | PASS after a fix | first compile failed on `-DCONFIGURED` (section 3.1); OTA image 1,096,848 B against 1,054,848 B for `rc.1` (+42,000 B), static DRAM about unchanged |
| K2 | PASS | plain upload onto the unkeyed `rc.1` unit |
| K3 | PASS | HA 2026.11.0 created and stored the key by itself about 11 s after the reboot; API without a key and with a wrong key refused, right key connects |
| K4 | PASS (reboot); power cycle NOT RUN | key kept across reboots |
| L3 | PASS | `push_ota.py` with the right key: accepted (about 7 s), committed (`probation_passed`) |
| L4 | PASS | wrong key refused (`Handshake MAC failure`) |
| L1 | NOT RUN | a plain upload onto the keyed unit is still accepted, as expected before the lock |
| L2, L5 to L8, D1, W, H, R | NOT RUN | |

**Figures (not a formal H run):** heap about 160 KB free, lowest LifeMin 130.4 KB; main loop stack free about 3.9 KB. Handshake
time was not measured directly.

**Loop stall:** in the 10 s window after the commit (commit at 30.1 s) the max loop was 101, 77 and 71 ms on three boots. The
unencrypted baseline from jig records (12-02 suite and `revert_after_commit` stress runs, 41 boots with a commit at 30 s) has, in
the same window, min 56, median 76, max 123 ms. So this stall is the commit moment, within the normal range and not attributable to
encryption (the commit flash write as cause is an inference). Before the commit the longest loop was 44, 56, 57 ms encrypted
(3 boots) against 43 to 53 ms, median 49, unencrypted (90 boots): possibly a few ms more, too few samples; recheck in stage 4.

**State left:** the board runs the spike image and is keyed in the live HA; a plain upload works. Going back to `rc.1` will make HA
ask to confirm "encryption removed". The build overwrote the main checkout's `dist/mitsubishi`, restored to the `rc.1` files
(hashes verified); the spike build is kept in `.build/spike-stage1/` (git-ignored). Section 7 (cleanup) is not done.

## 11. Results: OTA lock and port 80 on `main` (2026-12-02 evening)

Bench board, Mitsubishi, unofficial image from `0fd8d6c-dirty`, ELF sha `36baface`, keyed in the live HA. One encrypted upload
from the stage 1 image onto it, then four encrypted uploads from it (the capture of the first of these four was cut).
Serial console and network probes. A handshake-only probe (never sends image data) ran against 3232 during the boots.

| ID | Result | Evidence |
| :--- | :--- | :--- |
| L1 | PASS | full plain upload refused: `Authentication invalid (0x82)` |
| L2 | PASS | SHA256 client with an empty or guessed password, and a client without SHA256: refused |
| L3 | PASS | encrypted uploads accepted from the locked image, both slots, each committed (`probation_passed`) |
| L4 | PASS | wrong key: `Handshake MAC failure` |
| L5 | PASS on 4 captured boots (20 planned) | about 140 probes per boot, none accepted, no upload started; one probe per boot timed out |
| L6, L7, L8 | NOT RUN | |
| W1 | PASS | port 80 closed on the home network (port check, also confirmed by the owner) |
| W2 to W8, R | NOT RUN | |

Also seen: API refused without a key and connects with it; HA entry loaded and `device_boot` delivered; last lines before each
restart complete; LifeMax 54 to 58 ms; no "took a long time" warning; no panic, watchdog or brownout; rail minimum 3.29 V in
the health reports. The owner heard the board whine under the probe load; not investigated (the telemetry cannot show fast
spikes).

**Difference from section 3.2:** locking in `setup()` is not enough on its own. The API server loads its saved key in its own
`setup()`, which runs later, so "no key" at that point means "not known yet". The lock opens only once the API server is ready
and holds no key.

## 12. Results: hotspot and unkeyed unit, official Hisense build (2026-12-02 evening)

Bench board, official image of `95d7265`, ELF sha `ffe5efb1`, no key at boot. Serial console pasted by the owner; handshake-only
probes (no image data) and port checks from the development PC.

| ID | Result | Evidence |
| :--- | :--- | :--- |
| L6 | PASS (handshake probes, no full image) | HA set a key while running: `Disconnecting all clients to reset PSK`, then `OTA lock: locked` in the same boot; probes about 30 s and later refused (`Password mismatch`, `SHA256 required`) |
| L7 | NOT RUN | the board reported `OTA lock: open (no API key, plain uploads accepted)`; no plain upload was attempted |
| W1 | PASS | port 80 refused on the home network after the hotspot session |
| W2 | PASS | Wi-Fi switched off: `Starting fallback AP` about 90 s later; new network saved on the setup page, connected without a reboot (scan list not reported) |
| W5 | PASS for leaving the hotspot | joined a different network from the setup page; port 80 closed afterwards. The return of the old network was not tested |
| W3, W4, W6, W7, W8 | NOT RUN | |

Also seen:
- At the switch from hotspot to the new network: one loop of 141 ms, `wifi took a long time for an operation (110 ms)`. From
  source: `disable_ap_()` calls `CaptivePortal::end()`, the web server really stops there, and ESP-IDF `httpd_stop` waits in
  100 ms steps. Later loops back to normal (at most 58 ms).
- HA held an old key while the board had none: `Noise handoff failed HANDSHAKESTATE_READ_FAILED`, expired authentication in HA;
  the owner cleared the key and set the device up again.
- The setup page logs the saved Wi-Fi password on the serial console (owner: left as is).
- No panic or brownout up to 9 minutes 30 s; rail minimum 3.28 V in the health reports; Wi-Fi signal dipped to -83 dBm for a short
  while without a disconnect.

