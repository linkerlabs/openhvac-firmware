# Climate entity stays usable in Safe Recovery (handoff from the Home Assistant side)

Status (2026-12-13): **built 2026-12-12, fails on the board** (`0.1.0-rc.2`: the card shows `off`, and a command's mode or
target appears on it; cause not investigated). Intended: the climate entity reads "unknown" (not "unavailable":
ESPHome has no per-entity availability for climate): `openhvac_core` clears `has_state` after every publish in Safe Recovery.
To check on a board: the card is empty after entering Safe Recovery and stays empty after a command. The library's other
entities (vane selects, sensors) are unchanged. For the firmware session that picks it up. The Home Assistant integration
(`ha-linkerlabs`) already shows the state (see "What the Home Assistant side does"); this closes the part only the firmware can.

## The problem

Since `39b469a` Safe Recovery marks the HVAC library failed (`mark_failed()` in `OpenHVACCore::setup`), so the air conditioner is not
controlled until a requested restart, a power cycle or a new image. The air conditioner itself keeps its last setting and runs its
own thermostat and remote, which is fine for a split unit, but a user whose heating or cooling depends on Home Assistant gets no
control and **no sign on the thermostat card**: the climate entity is still there, still shows the last mode and temperature, and
accepts commands that go nowhere. Fail-silent, not fail-safe.

Home Assistant's own warning for this (Repairs error, panel "AC not controlled") reaches only users who open Repairs or the panel.
The place a user looks and automations act on is the climate entity.

## What we ask

While `hvac_disabled` is true, the climate entity (and any entity the disabled library owns) should read **unavailable** in Home
Assistant, not a stale value. Options, simplest first:

1. Make the library's entities report unavailable when the component is failed (ESPHome entities have no per-entity availability
   switch for climate; check whether publishing nothing, or stopping the API availability for that entity, is possible in the
   ESPHome version we pin).
2. If ESPHome cannot do it per entity: do not register the climate entity at all in Safe Recovery (it reappears after the
   restart). Check that a missing entity does not break the Home Assistant side (entities of ours attach to the ESPHome device, not
   to the climate entity).
3. At minimum, reject `control()` calls with a logged warning and an event (today the fault tests only check that they are harmless).

Whichever is chosen: it must follow the same rule as `hvac_disabled` (set at the boot that enters Safe Recovery, gone at the boot that
leaves it), and `safe_recovery_entered.hvac_disabled` stays the single source of truth for Home Assistant.

## What the Home Assistant side does (so you can rely on it)

- `safe_recovery_entered` with `hvac_disabled: true` raises a Repairs **error** `hvac_disabled` on the device ("not controlling the
  air conditioner", the AC runs on its own, restart or unplug), sets the health reason to a fault and shows "AC not controlled" on
  the panel card. Firmware without the flag keeps the old warning.
- Every clear path ends it: a new boot (`device_boot` with another `boot_id`), a reconcile when the board reports `unstable_boots == 0`,
  and the old `safe_recovery_cleared` for firmware that still sends it.
- It does not depend on this request: it works with the climate entity as it is today.

## Do not break

- `safe_recovery_entered` keys and the contract copy (`contract/ha_contract.json`, mirrored in `ha-linkerlabs/tests/fixtures`).
- `tests/cpp/test_system_lifecycle.cpp` cases for Safe Recovery and the re-arm on a requested restart.

## Acceptance

- On a bench board forced into Safe Recovery (`fault_hvac_hang_*` images, see `docs/guides/bench/fault_bench_runbook.md`), the climate entity is
  unavailable (or absent) in Home Assistant until the restart, and normal again after it.
- No change when not in Safe Recovery.

## Open questions

- Is per-entity availability possible for the pinned ESPHome climate component, or is option 2 the realistic one?
- Should the setup-hotspot / status LED pattern for Safe Recovery also say "not controlling" (separate from this request)?
