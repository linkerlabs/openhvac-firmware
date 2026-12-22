# Checkpoint: OpenHVAC firmware (2026-12-13)

The one list of where things stand and what is left. Current behaviour is described in [`docs/`](docs/README.md); how it was
decided and proven is in git history (`git log -p -- checkpoint.md`), `openhvac-production/docs/firmware-notes/checkpoint_history.md`
and [`checkpoint_safe.md`](checkpoint_safe.md).

## Where it stands

- **Built:** brand firmware for Mitsubishi (UART) and Hisense (RS-485), trial and rollback, Safe Recovery that disables the HVAC
  library, encrypted API, OTA and diagnostics once Home Assistant sets a key, password on the setup hotspot (LinkerLabs units),
  library versions pinned by commit, DIY path.
- **Real-world use (owner):** runs on the owner's own Hisense unit and on soaking units in the house; flashing, OTA, Wi-Fi and
  security are exercised all the time. Not on a real Mitsubishi unit (accepted; the jig emulates one).
- **Tested by hand (owner, reported 2026-12-13):** setup end to end (hotspot, Wi-Fi, add in Home Assistant), repeatedly;
  wrong Wi-Fi password: the hotspot stayed on; Wi-Fi off and on again: the unit came back online.
- **Soak so far (owner, reported 2026-12-13):** the Hisense unit on a real air conditioner for two weeks, updated only over
  the air, UART working throughout. These were earlier images, not `0.1.0-rc.2`.
- **No unit is in anyone else's hands.** Testers from January 2027, around the 15th.

## Fault tests on `0.1.0-rc.2` (commit `141a89f`, bench board, 2026-12-13)

- OTA bench, full run with R1-R6: 20 cases, valid; 19 pass, A2 fails (low: one 22-byte frame shown as 7+15 bytes at the trial commit).
  Records: jig `records/ota_bench/2026-12-13T12-58-13Z_all_rc2/AUDIT.md`.
- Hang tests: early, late and timer hang reach Safe Recovery with the library stopped. Power cycle and restart from HA re-arm it, and
  recovery returns. Encrypted rescue upload from Safe Recovery accepted and committed.
- Periodic hang (every 10 min): resets each time, never reaches recovery, as documented.
- Not run: the hotspot upload in recovery (needs a phone). Board restored with `recover`: Mitsubishi `rc.2`, online and keyed.

## Before the testers

In order. **`0.1.0-rc.2` is frozen at commit `141a89f` (2026-12-13)**; later commits change docs and bench tools only. The
`rc.2` tags are local: before the real release delete them or publish as `rc.3`, or the pipeline treats `rc.2` as taken.

1. **LICENSE file.** The README says MIT and there is no file. Settle what ESPHome's GPLv3 C++ runtime means for published images.
2. **Releases on GitHub.** On 2026-12-12 GitHub has no release and no tag for this repository, while `channels.json` on `main`
   links `0.1.0-rc.1` downloads (404). Publish a release or empty the catalog. The local `rc.1` tags will be listed by the next
   release's sync, which asks before deleting them.
3. **Soak the frozen `rc.2`** (not started; the Hisense unit needs updating to it) untouched for two weeks or more: free and minimum heap,
   longest loop, reset reason at start and end; router off, power cuts, Home Assistant restarts now and then.
4. **One real release through the pipeline**, then update a board from Home Assistant with what it published.
5. **End-to-end fault testing:** done on the local `rc.2` build (above). Run it once more on the published files in early
   January, with the hotspot upload in Safe Recovery.
6. **Onboarding as a stranger:** phone, setup hotspot, Wi-Fi, add in Home Assistant.
7. **First tester (Mitsubishi):** say it has not run on a real unit; check connector and supply; record the indoor unit model,
   each control and its read-back, changes from the original remote, heap and reset reason after a few days; confirm the remote
   still works with the dongle unplugged. Hisense testers a week or two later.

## Not recorded as tested

Strike what the owner has since done.

- Upload through the setup hotspot on a keyed unit; a plain upload on an unkeyed unit; Safe Recovery on a keyed unit refusing plain.
- Key reset from the hotspot page; a second and third hotspot session without a reboot; the old network coming back.
- Fail-safe: a long soak of the image with the fix.
- Setup state and reset scopes: only `factory_reset` scope `full` is recorded as run by the owner.
- DIY: an OTA onto a DIY image, a generic ESP32 dev board with a real air conditioner.

## Open, known and accepted

Seen once, log only: in the bench's scheduler-hang case on 2026-12-13, Home Assistant had not reconnected about 28 s after
Wi-Fi came up on the baseline boot, and no event from that boot arrived before the next push. A second time means an
investigation.

| Item | State |
| :--- | :--- |
| Unannounced reset in the middle of an OTA (F1), self-reset after a slot swap (A4b) | each seen once, parked until a second time |
| A hang rarer than every 5 minutes never reaches Safe Recovery | accepted; windowed count is a later option |
| A future PCB revision borrows the last pin map (F-04) | fix before a new revision exists |
| 49.7-day `millis()` wrap: `diag_server.cpp` compares `millis() > watchdog_deadline_ms_`, so a diagnostics session open within about 10 s of the wrap drops early or does not time out | read 2026-12-13 (`openhvac_core`, `captive_portal` only); fix in the next build: `(int32_t)(millis() - deadline) > 0` |
| Same wrap: reported uptime and previous-boot last uptime restart at 0; a unit that never heard the AC can show the start-up grace state again | display only, accepted |
| Safe Recovery thermostat should read "unknown" (`ab2a9c9`); on the bench HA shows `off`, not "unknown", and a command's mode or target appears on the card | confirmed twice on 2026-12-13; display only, nothing is sent to the AC |
| Images are not signed by us and the device does not verify signatures | before selling, with an EU review (RED / CRA) |
| Diagnostics port is readable on an unkeyed unit; the setup hotspot of a DIY unit is open | by design |
| Home Assistant: `hvac_disabled`, climate unavailable in Safe Recovery, device naming | handoffs in `openhvac-production/docs/firmware-notes/`; state not verified from here |

## Later

Rev 1.1 (VIN sense on `GPIO36`; check input protection and the divider before ordering), RS-485 as a board variant, RX-line
sensing, previous-boot evidence in `safe_recovery_entered`, jig variant selection. One purpose per board spin; 1.0 stays
supported.

## Working rules

- The owner directs: discuss designs first; ask before touching hardware, committing, pushing or changing another repository.
  No AI attribution in commits. A history rewrite needs a fresh OK.
- Full bench suite after changes to OTA, boot or rollback code and on the release candidate; ask before `run all` (it restarts
  the live Home Assistant). A one-off oddity gets a line here, a second occurrence an investigation.
- A finding blocks testers only if it can brick a unit, lose settings or hide a failure from the user.
- Any OpenHVAC image of any brand installs on any board; no brand lock-in. No legacy or fallback code while no units are in the field.
- OTA changes need two OTAs on a board (onto and from the new image). At each ESPHome upgrade, check that a keyed unit refuses a
  plain upload (see [`docs/checkpoints/`](docs/checkpoints/README.md)).
