# ESPHome coupling: what we patch, what can break (2026-12-12)

Status: **reduced set approved and done** (rollback guard, library pins, upgrade checklist). The tables below describe the state
before that. Based on reading this repository and the
installed ESPHome 2026.10.2 source; no other ESPHome version was built against.

## Summary

The firmware builds only against a pinned ESPHome (2026.10.2). A compile error on an upgrade is the easy case. The risk is the
assumptions that would **break without an error**: the build stays green and a protection is gone.

## What depends on ESPHome internals

| # | What we do | Where | If upstream changes | Noticed? |
| :-: | :--- | :--- | :--- | :--- |
| 1 | Replace `ComponentManifest.__init__` and `.resources`, so sources under `modules/<group>/` are compiled | `components/openhvac_core/__init__.py` | signature change: build fails; other changes to file collection are overwritten by our copy | partly |
| 2 | Fork of the whole `captive_portal` component, overriding the built-in one | `components/captive_portal/` | upstream fixes (also security fixes) never reach us | **no** |
| 3 | Set `USE_OTA_ROLLBACK` ourselves with `safe_mode` disabled, so a new image stays on probation until we seal it | `components/openhvac_core/__init__.py` | the HAL marks every new image valid at boot: no rollback | **no** |
| 4 | Factory reset erases the NVS namespace `esphome` (saved Wi-Fi) | `modules/setup/setup_state.h` | reset reports success and keeps the Wi-Fi | **no** |
| 5 | Six IDF functions wrapped at link time to keep libraries off the console UART | `__wrap_*` in `modules/hvac/uart_sandbox.cpp` | a library or ESPHome using another call gets through | **no** |
| 6 | OTA lock: `password: ""` compiles the password path, the password is set at run time | `yaml/services/common.yaml`, `modules/security/security_glue.cpp` | API change: build fails; changed meaning of an empty password: silent | partly |
| 7 | Brand guard reverts a wrong image from an OTA-completed listener, before the reboot | `modules/lifecycle/ota_slot_manager.cpp` | if the reboot no longer waits for listeners, a wrong image boots | partly |
| 8 | Wi-Fi gate, setup hotspot and events use the Wi-Fi, API and logger components directly | `modules/lifecycle/`, `modules/setup/`, `modules/events/` | build fails; changed behaviour or setup order: silent | partly |
| 9 | HVAC libraries fetched by git tag | `yaml/brands/`, `yaml/experimental/` | a moved tag changes the code we ship | **no** |

## Details

**1. Loader patch.** ESPHome 2026.10.2 has a `recursive_sources` flag of its own, but it goes only one folder deep and a
component cannot switch it on. Nearly all of our sources are two folders deep, so the patch is still needed. Our replacement
also applies to ESPHome's own core manifest, the one upstream user of the flag. The result is the same today (core has nothing
two folders deep), but it need not stay so. This is audit item F-27.

**2. Captive portal.** `__init__.py` and the DNS server are identical to 2026.10.2. `captive_portal.cpp` and `.h` differ
heavily (about 270 changed lines): status JSON, key reset, hotspot-only actions, our page. The fork's baseline version is
not recorded anywhere in the component.

**3. Rollback.** The build guard `ota-rollback-define` checks that *our* define is in the generated `defines.h`, not that the
HAL still obeys it. This is the most serious silent case: it removes the main protection against a bad update.

**5. UART sandbox.** Wrapped: `uart_param_config`, `uart_set_pin`, `uart_set_baudrate`, `uart_set_line_inverse`,
`uart_driver_delete`, `gpio_reset_pin`; all six are in the Mitsubishi link map. Not wrapped, although ESPHome or a library
calls some of them: `uart_driver_install`, `uart_set_mode`, the RX threshold and timeout setters, and the single parity,
stop-bit and word-length setters. No build guard checks that the wrap flags are still applied; the host tests cover only the
decision logic.

**9. Pins.** The Docker image is pinned by tag, not digest. CI compiles only Hisense and Mitsubishi; the experimental brands
are checked for configuration only, so their libraries can stop compiling unnoticed.

## What protects us today

- The ESPHome pin, checked by `tests/test_esphome_pin.py` and by `build.py` for a host install.
- `toolchain/build_guards.py`: native OTA, setup hotspot, partitions, sdkconfig and the rollback define.
- Nothing builds against a newer ESPHome, so an upgrade is the first time any of the above is tested.

## Decided (owner, 2026-12-12)

Only what is silent, serious and not caught by something that runs anyway gets a guard.

| Item | Decision |
| :--- | :--- |
| Rollback (3) | **done:** build guard `ota-rollback-hal` reads the HAL that is being compiled |
| Library pins (9) | **done:** commit hashes with the tag as a comment; a test keeps tag and reported version equal |
| Factory reset, console wraps, captive portal (4, 5, 2) | no guard: the checklist below |
| Loader patch (1), scheduled build against the newest ESPHome | left as they are |

## Checklist for every ESPHome upgrade

The guard only shows that the code still looks as expected. These show that the unit still behaves:

1. Read the release notes for OTA, rollback, preferences, the component loader and UART.
2. Compare upstream `components/captive_portal/` between the old and the new version, and port what matters into our copy.
3. Run all tests and compile every brand, the experimental ones too.
4. On a bench board, run the rollback bench: **a deliberately bad image rolls back**.
5. Factory reset: the board **forgets the Wi-Fi**.
6. OTA: an unkeyed board accepts an upload; a keyed board accepts only the encrypted one; the setup hotspot upload works.
7. Console: after the HVAC library starts, the console on UART0 still prints and the HVAC bus talks.
