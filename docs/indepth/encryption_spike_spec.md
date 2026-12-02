# Spike Specification: encryption and authentication

> **Status (2026-12-02): draft for the owner to agree. Nothing here is built or proven on hardware.**
> ESPHome and Home Assistant behaviour comes from reading their source (ESPHome 2026.10.2, HA 2026.11.0). One configuration was
> validated with `esphome config` (section 3.4); nothing was compiled. The design agreed so far is in `checkpoint.md` section 8.
> The code of this spike is **throwaway**: it answers questions, it is not merged.

## 1. Goal

Answer, on the bench board, whether the agreed design works:

1. A keyed dongle refuses every unauthenticated firmware upload, with no gap at boot.
2. Home Assistant's key can protect the API, OTA 3232 and diagnostics 8888.
3. Nothing listens on the home network that gives control without the key.
4. A dongle can always be recovered.
5. The update trial still passes with encryption running.

**Not in this spike:** `ha-linkerlabs` changes (`ha-linkerlabs/docs/encryption_handoff.md`), the reset button's final UI, firmware
signing, a hotspot password, release or migration work.

## 2. Rules

- Work in a git worktree on a branch named `spike/encryption`. No commit to `main`, no push, no release, no version bump.
- Only the bench board. The owner agrees before each of these: flashing it, keying it in the **live** Home Assistant, restarting HA.
- The key is never printed, logged, committed or put on a command line. Scripts read it from an environment variable.
- Before any build, copy `dist/` aside. The production tool has staged a worktree build into the main checkout's `dist/` before
  (`checkpoint.md` section 8). Check where every image lands.

## 3. Changes on the spike branch

### 3.1 YAML (`yaml/services/common.yaml`)

| Change | Why |
| :--- | :--- |
| `api:` gets `encryption:` with no key | HA creates and sends the key |
| `ota` platform `esphome` gets an `id` and `password: ""` | compiles the password path, so a password can be set at run time |
| `ota` platform `web_server` stays | the setup hotspot uploads through it |
| `web_server:` block removed | no ESPHome web page, no entity controls, no log stream |

Removing `web_server:` **alone is not enough and would be unsafe**: see 3.3.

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
`esphome config` (ESPHome 2026.10.2). `captive_portal` stays valid without `web_server`. Not compiled, not run.

### 3.5 Diagnostics 8888 (`modules/telemetry/diag_server.*`)

| Rule | Detail |
| :--- | :--- |
| Unkeyed | plain, as today |
| Keyed | Noise `NNpsk0_25519_ChaChaPoly_SHA256` with the API server's context (`esphome::noise::NoiseResponderHandshake`) |
| Prologue | our own, proposal `"OHVDiagInit"`, so a handshake cannot be replayed between ports |
| Framing | as ESPHome: `0x01`, 16-bit big-endian length, payload; at most 1024 bytes of plaintext per frame |
| Before the handshake succeeds | send nothing: no snapshot, no banner |
| Handshake | non-blocking, 5 s limit (proposal), then close |
| New connection | waits in a pending slot; it replaces the active client **only after it has authenticated** |
| Key set, changed or cleared | close the active client |

Test client: a throwaway Python script run in the ESPHome Docker image (it has `aioesphomeapi.noise.NoiseHandshake`).

### 3.6 Key reset on the hotspot (minimum for the spike)

`POST /resetkey`, accepted **only** while the portal is active, clears the stored API key. No styling. It is decided in
`portal_logic.h`, so it can be host-tested.

## 4. Preparation: prove the way back first

Do not flash a spike image until step 3 below has passed.

1. Keep a copy of a released `0.1.0-rc.1` Mitsubishi `factory.bin` and `ota.bin` outside `dist/`.
2. Confirm the jig is connected and the bench `recover` command runs: a serial factory reflash that **preserves Wi-Fi**.
3. Run it once on the current image and see the board return.

**Know this:** `recover` keeps the NVS region, so a stored key survives it. Flashing an unencrypted image still opens the unit,
because that image ignores the key. To erase the key afterwards, call `factory_reset` with scope `full`, or erase the whole flash.
`recover` takes its factory image from `dist/`: check that it holds an unencrypted one.

## 5. Test plan

Uploads in the spike use ESPHome's own uploader (`esphome.espota2` in Docker), which already speaks Noise.
`ha-linkerlabs` is not changed.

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
| L1 | Plain upload to the keyed unit, from the current `push_ota.py` | refused (expected: error `0x82`); nothing written; unit keeps running |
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
| D1 | Unkeyed | plain stream, as today |
| D2 | Keyed, plain client (`nc`) | receives no data; closed within the limit |
| D3 | Keyed, right key | snapshot and live stream decrypt correctly |
| D4 | Keyed, wrong key | closed, no data |
| D5 | Authenticated session running, then plain and wrong-key connections | the session is not interrupted |
| D6 | Idle, half-open and rapid repeated connections for 5 min | no loop stall over the gate, no reboot, heap returns to the start value |

### 5.5 Health and trial

Record these with the API connected, a diagnostics client streaming and, separately, during an encrypted upload.

| ID | Measure | Pass |
| :--- | :--- | :--- |
| H1 | Minimum free heap and largest free block | above the trial gates (25,600 B and 16,384 B) with clear margin |
| H2 | Main loop stack headroom during handshakes | above 1,024 B |
| H3 | Longest loop stall: API handshake, 8888 handshake, OTA handshake | the trial's scheduler and loop checks still pass; values recorded and compared with today's |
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
- Without Home Assistant, a keyed unit can only be reached through the hotspot or with its key.
- `docs/indepth/captive_portal.md` (it documents the station-mode page on purpose) and `docs/firmware.md` need updating.
