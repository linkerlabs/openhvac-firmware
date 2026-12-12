# Module Specification: Setup State and Factory Reset

> `components/openhvac_core/modules/setup/setup_state.{h,cpp}`, `modules/commands/core_commands.{h,cpp}`.
> Tests: `test_setup_state`, `test_core_commands`. Services and events: [`ha_interface_reference.md`](ha_interface_reference.md).

## 1. What it is

One durable bit that tells Home Assistant whether onboarding already happened. It is **advisory**: it never gates the HVAC
driver, the UART or Wi-Fi. A TX lock behind it was rejected (boards ship with the right harness, and a lock would break the
factory test and DIY users).

| State | Meaning | Stored as |
| :--- | :--- | :--- |
| `virgin` | raise onboarding | anything else: key or namespace absent, wrong value, NVS unreadable |
| `configured` | setup finished | NVS `ohv_setup` / `done` = `0xA5` |

The positive state is stored, so a fresh or erased NVS is `virgin` with no factory step and every failure fails to `virgin`.
The namespace is its own on purpose: `reset_hvac_config` and a brand switch erase `hvac_cfg`.

## 2. `complete_setup`

Writes the key once, on `virgin` to `configured`; a repeat call writes nothing. Answer: `setup_state_changed` with `changed`
and `persisted`. Home Assistant calls it after onboarding and, when it switched the brand, only **after the new image is
committed**: otherwise a rolled-back trial would leave a configured unit on the old brand.

## 3. `factory_reset(confirm, scope)`

| Scope | Erases | Restart | Afterwards |
| :--- | :--- | :--- | :--- |
| `setup` | the flag, the HVAC recipe | no | stays on Wi-Fi, onboarding can run again |
| `full` | the flag, the recipe, the ESPHome preferences (Wi-Fi, API key) | after 1 s | setup hotspot until Wi-Fi is entered |

Both keep identity (`factory_data`, eFuse), firmware, brand and firmware history.

A call is refused (log only, nothing erased) unless `confirm` is exactly `FACTORY_RESET` and `scope` is exactly `setup` or
`full`; `full` is also refused while an image is on OTA trial, because erasing Wi-Fi would corrupt the Wi-Fi gate.

**Order:** flag, recipe, Wi-Fi last, stopping at the first failure. A power cut in the middle leaves a unit that is `virgin`
and still reachable. The restart is a plain `esp_restart()`: `App.safe_reboot()` would write pending preferences back into
the namespace just erased. The truth for Home Assistant is the next `device_boot`, not the event.

## 4. ESPHome dependency

The `full` scope erases the NVS namespace `esphome` directly (ESPHome's own reset would wipe the whole partition, history
included). If ESPHome moves its preferences, the reset reports success and keeps the Wi-Fi: check it at every upgrade.

A unit with Wi-Fi compiled into its YAML keeps that Wi-Fi after a reset.
