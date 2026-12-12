# Checkpoint: OpenHVAC firmware (2026-12-12)

The one list of where things stand and what is left. Current behaviour is described in [`docs/`](docs/README.md); how it was
decided and proven is in git history (`git log -p -- checkpoint.md`), [`docs/notes/checkpoint_history.md`](docs/notes/checkpoint_history.md)
and [`checkpoint_safe.md`](checkpoint_safe.md).

## Where it stands

- **Built:** brand firmware for Mitsubishi (UART) and Hisense (RS-485), trial and rollback, Safe Recovery that disables the HVAC
  library, encrypted API, OTA and diagnostics once Home Assistant sets a key, password on the setup hotspot (LinkerLabs units),
  library versions pinned by commit, DIY path.
- **Real-world use (owner):** runs on the owner's own Hisense unit and on soaking units in the house; flashing, OTA, Wi-Fi and
  security are exercised all the time. Not on a real Mitsubishi unit (accepted; the jig emulates one).
- **No unit is in anyone else's hands.** Testers from January 2027, around the 15th.

## Before the testers

In order. Official release and end-to-end fault testing are the owner's next step.

1. **LICENSE file.** The README says MIT and there is no file. Settle what ESPHome's GPLv3 C++ runtime means for published images.
2. **Releases on GitHub.** On 2026-12-12 GitHub has no release and no tag for this repository, while `channels.json` on `main`
   links `0.1.0-rc.1` downloads (404). Publish a release or empty the catalog. The local `rc.1` tags will be listed by the next
   release's sync, which asks before deleting them.
3. **Freeze a release candidate** (suggested by 20 December) and soak it untouched for two weeks or more: free and minimum heap,
   longest loop, reset reason at start and end; router off, power cuts, Home Assistant restarts now and then.
4. **One real release through the pipeline**, then update a board from Home Assistant with what it published.
5. **End-to-end fault testing** on that image, including a rescue upload from Safe Recovery.
6. **Onboarding as a stranger:** phone, setup hotspot, Wi-Fi, add in Home Assistant.
7. **First tester (Mitsubishi):** say it has not run on a real unit; check connector and supply; record the indoor unit model,
   each control and its read-back, changes from the original remote, heap and reset reason after a few days; confirm the remote
   still works with the dongle unplugged. Hisense testers a week or two later.

## Not recorded as tested

Strike what the owner has since done.

- Upload through the setup hotspot on a keyed unit; a plain upload on an unkeyed unit; Safe Recovery on a keyed unit refusing plain.
- Key reset from the hotspot page; a second and third hotspot session without a reboot; the old network coming back.
- Fail-safe: the periodic-hang case (T8); a long soak of the image with the fix.
- Setup state and reset scopes: only `factory_reset` scope `full` is recorded as run by the owner.
- DIY: an OTA onto a DIY image, a generic ESP32 dev board with a real air conditioner.

## Open, known and accepted

| Item | State |
| :--- | :--- |
| Unannounced reset in the middle of an OTA (F1), self-reset after a slot swap (A4b) | each seen once, parked until a second time |
| A hang rarer than every 5 minutes never reaches Safe Recovery | accepted; windowed count is a later option |
| A future PCB revision borrows the last pin map (F-04) | fix before a new revision exists |
| Images are not signed by us and the device does not verify signatures | before selling, with an EU review (RED / CRA) |
| Diagnostics port is readable on an unkeyed unit; the setup hotspot of a DIY unit is open | by design |
| Home Assistant: `hvac_disabled`, climate unavailable in Safe Recovery, device naming | handoffs in `docs/notes/`; state not verified from here |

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
