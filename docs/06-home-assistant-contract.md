# 6. The Home Assistant contract

> **In one minute.** The board talks to Home Assistant on two planes. ESPHome carries the thermostat (the `climate` entity). The
> LinkerLabs companion carries the lifecycle: events pushed by the board, telemetry slices read on demand, services to command
> it. The machine-readable contract is `contract/ha_contract.json`; the human description is the interface reference.

## What the board sends

- **Events** (pushed, mostly latched until Home Assistant is connected): `device_boot` first on every connect, then the latched story of the boot (rollback, Safe Recovery, trial, seal). Reference: [`indepth/ha_interface_reference.md`](indepth/ha_interface_reference.md) and [`indepth/events_and_status_led.md`](indepth/events_and_status_led.md).
- **Telemetry slices** (`static`, `live`, `ota`, `power`, `bus`, `system`), each a bounded JSON response: [`indepth/telemetry_and_diagnostics.md`](indepth/telemetry_and_diagnostics.md).
- **Console markers** `[OPENHVAC:...]`, one per event, for bench evidence.

## Naming

The device name is brand-free (`openhvac-<mac6>`); the climate takes the device name (`name: None`), so the entity is `climate.<area>_openhvac_<mac6>`. Brand is carried in the data, not in names ([`notes/device_naming_handoff.md`](notes/device_naming_handoff.md)).

## What changes the contract

A change to an event or slice updates `contract/ha_contract.json`, the interface reference and the companion's docs in the same step. The companion's side is documented in `ha-linkerlabs/docs/07-identity-and-events.md`. Outstanding hand-offs to Home Assistant are listed in [chapter 10](10-quality-and-open-items.md).

---

**Back:** [5. Security and the setup hotspot](05-security-and-setup.md)  ·  **Next:** [7. Hardware and factory](07-hardware-and-factory.md)  ·  [Map](README.md)
