# Device and hotspot naming (handoff from the Home Assistant side)

Status (2026-12-11): **problem found and agreed in discussion with the owner; the firmware change is NOT decided or built.** This
file is for the firmware session that picks it up later. The Home Assistant integration (`ha-linkerlabs`) works around it meanwhile
and does not need the firmware change to behave correctly.

## The problem

Every board of one AC brand carries the same human name, so a home with two or more adapters cannot tell them apart in Home
Assistant, in the setup hotspot list, or in the panel.

| Where | Today | Differs per board? |
| :--- | :--- | :--- |
| ESPHome hostname / device name | `openhvac-<mac6>` (`esphome.name: openhvac` + `name_add_mac_suffix: true`, `yaml/services/common.yaml`) | yes (the only place) |
| `friendly_name` | `"<Brand> - OpenHVAC"` (`toolchain/composer.py`, one value per brand) | no |
| Setup hotspot SSID | `"${friendly_name} Setup"` (`yaml/services/common.yaml`) | no |
| Home Assistant device name | taken from `friendly_name` on every connect | no |

Seen on a real Home Assistant with two Hisense boards: both devices and both ESPHome entries are called "Hisense - OpenHVAC".
Entity ids are built from the device name when an entity is first registered, so they collide (`_2`) or keep a stale brand: a
device later switched from Mitsubishi to Hisense kept `button.living_room_mitsubishi_openhvac_restart_controller`. The brand is a
software choice that changes with an OTA brand switch, while the board is the same; it does not belong in the name.

Why it matters beyond cosmetics: two unconfigured boards in range show the same hotspot name, and the first-time setup flow that is
planned in the panel has to tell the user which network to join.

## What the Home Assistant side does (so you can rely on it)

- It stops renaming the ESPHome device and the ESPHome entry title. (It was a tug of war: Home Assistant's ESPHome integration puts
  the board's `friendly_name` back on every reconnect, and never touches the user's own device name.)
- The panel builds its own display name: the user's name if set, else the device name with the MAC suffix appended when it is not
  already there. It does not depend on what the firmware sends. Nothing changes for the integration when the firmware ships a better name.
- The brand is shown in the panel as its own field (from `brand` in the boot payload and the `_linkerlabs` mDNS record), not by name.

## Proposal (owner to confirm)

1. `friendly_name` becomes brand-free: `"OpenHVAC"` (composer substitution and the brand YAMLs that use `${friendly_name}`), so the
   suffix gives `OpenHVAC 92C2D4` in Home Assistant. **Verify first on a board** whether ESPHome appends the suffix to `friendly_name`
   itself when `name_add_mac_suffix` is on: ESPHome's documentation only states it for `name` (`<name>-aabbcc`). If it does not,
   the unique part has to come from somewhere else (for example the hostname only).
2. The setup hotspot gets the unique part too, for example `"OpenHVAC 92C2D4 Setup"`, so it matches the label and QR the jig
   prints. Check the SSID length limit (32 bytes) and whether a runtime value (the MAC suffix) can be put into `wifi.ap.ssid`
   without an ESPHome patch; otherwise drop the custom `ssid:` and look at what ESPHome's own fallback name becomes.
3. Check the jig label text and `docs/indepth/captive_portal.md` / `setup_state_wp_setup1.md`, which quote `<friendly_name> Setup`.

## Do not break (the integration depends on these)

- The hostname keeps the prefix `openhvac-` and the project stays `linkerlabs.openhvac` (`esphome.project.name`), model `openhvac`.
  Home Assistant recognises a board as ours from these (manufacturer, model, hostname, project name); a name that no longer contains
  `openhvac` anywhere would hide the board from discovery.
- The `_linkerlabs._tcp` mDNS record keeps `mac`, `model` and `brand`.
- Tests that pin the current strings must move together: `tests/test_composer.py` (expects `"<Brand> - OpenHVAC"`),
  `tests/test_build_guards.py` (the recovery AP check uses `"${friendly_name} Setup"`).
- No migration: the product is not deployed (testers start in January). Existing devices in a test home keep their old names and
  entity ids until the user renames them; Home Assistant picks up the new `friendly_name` at the next reconnect.

## Acceptance (on a board)

- Two boards of the same brand show two different names in Home Assistant (device list and entity ids) and two different hotspot
  names while both are in setup mode.
- A brand switch by OTA does not change the device name.
- The board is still discovered and adopted by the integration (hostname, project, model unchanged).
- Host tests and `python build.py --test` pass with the changed strings.

## Open questions

- Does ESPHome suffix `friendly_name` and the hotspot name itself? (decides how much YAML change is needed)
- Name the product "OpenHVAC" or "LinkerLabs OpenHVAC"? (Home Assistant shows the manufacturer separately.)
- Does the jig label print the hotspot name? If so the new name must reach the label.

## Firmware side done and board-checked (2026-12-11, firmware session)

- **Correction to the table above:** the firmware never set `esphome: friendly_name` (only a substitution), so the device's own friendly name was empty and Home Assistant named an unrenamed board from the hostname (`Openhvac-934Fc8`). The shared name on a board came from the integration's rename and from the climate entity name (`${friendly_name}`, brand included, so entity ids carried the brand). The hotspot name was a literal without a per-board part.
- **Built:** `esphome: friendly_name: OpenHVAC` (composer: brand-free; ESPHome appends the MAC suffix), the climate entities are `name: None` (the main entity takes the device name), and the core inserts the board's MAC suffix into the hotspot name before Wi-Fi starts (`apply_setup_ap_name()`, `modules/utils/setup_ap_name.h`, 32-byte guard that keeps the suffix; host tests in `tests/cpp/test_setup_ap_name.cpp`).
- **Board result (bench board `...63:a8`):** console `Setup hotspot name: OpenHVAC 9363A8 Setup`; Home Assistant: device `OpenHVAC 9363a8`, entity `climate.hallway_openhvac_9363a8` (no brand). Hostname, project and model unchanged (still discovered). Entity ids of a unit that ran an older image change (new entity), old ones go unavailable.
- **Not checked on a board:** the hotspot actually broadcasting the new name (the bench board has Wi-Fi saved, so no hotspot starts); case: the hotspot suffix is uppercase, Home Assistant shows what ESPHome builds (lowercase `9363a8`).
