# Module Specification: Build Guards for the No-USB Update and Recovery Paths

> `toolchain/build_guards.py`, called from `toolchain/composer.py` and `toolchain/artifacts.py`.
> Follows [`MODULE_TEMPLATE.md`](MODULE_TEMPLATE.md) where it applies to a build tool.
> Runtime counterpart: [`system_lifecycle_and_ota.md`](system_lifecycle_and_ota.md).

---

## 1. Domain Identity & Bounded Context

| Attribute | Specification |
| :--- | :--- |
| **Module Name** | `toolchain.build_guards` (`BuildGuardError`, `check_*`, `run_yaml_guards`, `run_output_guards`) |
| **Source** | `toolchain/build_guards.py` (standard library only) |
| **Tests** | `tests/test_build_guards.py`: a good fixture and one or more bad fixtures per guard, plus the real repository files |
| **Domain Scope** | Fail the build when a change would remove a way to reach, update or recover a dongle that has no USB port |
| **Callers** | `compose_target()` (YAML guards, right after the target config is written), `stage_brand_artifacts()` (output guards, after the descriptor guard); `build.py` turns `BuildGuardError` into a clean error and exit code 1 |

### 1.1 Architectural Purpose

The dongle has no USB port. Four things keep it reachable and updatable: native OTA on port 3232, the Wi-Fi setup hotspot
with its captive portal, the NVS partition that holds the Wi-Fi credentials, and the bootloader's app rollback with a
watchdog that actually resets a hung firmware. Each of them can be broken by an innocent-looking change (a YAML edit, a new
sdkconfig option, a resized partition) without any test noticing, and the failure only shows on a device that can then be
fixed only with the factory jig. The guards turn each assumption into a build failure whose message says **WHAT** broke,
**WHY** it matters for a device without USB, and **HOW** to fix it.

### 1.2 Boundary Guardrails

- **Owns:** the list of invariants below and the text of their failure messages.
- **Does not own:** the descriptor guard (`toolchain/binary_inspector.py`, "the OTA image has an OpenHVAC descriptor at 0x120"),
  the hardware identity checks, or the runtime behaviour (`SystemLifecycle`). It reads files, never changes them.
- **Fail closed:** a guard that cannot read its input (for example the generated sdkconfig) fails, because it cannot prove the
  invariant.

---

## 2. Architecture

```mermaid
flowchart LR
    C[compose_target] -->|run_yaml_guards| Y[(board, common.yaml, core.yaml, brand YAML)]
    S[stage_brand_artifacts] -->|run_output_guards| O[(sdkconfig, defines.h, partitions.csv of the build)]
    Y --> G1[wifi-recovery-ap / -portal / ota-native / -port]
    O --> G2[sdkconfig / ota-downgrade-protection / ota-rollback-define / ota-rollback-hal / partition-nvs-*]
    G1 --> E[BuildGuardError: WHAT, WHY, FIX]
    G2 --> E
```

The YAML guards run on the package files the composed target includes (there is no YAML parser in the standard library; a
small top-level-key scanner is used, comments are ignored). The output guards run after a real compile.

---

## 3. The Guards

| Guard | Stage | What it checks | What it protects | How to fix a failure |
| :--- | :--- | :--- | :--- | :--- |
| `wifi-recovery-ap` | compose | The merged config has `wifi:` with an `ap:` child | The setup hotspot is the only way to give a USB-less dongle new Wi-Fi credentials (router change, wrong password) | Keep `wifi: ap:` in `yaml/services/common.yaml`; do not override it in a board or brand file |
| `wifi-recovery-portal` | compose | The merged config has a top-level `captive_portal:` | The hotspot is useless without the page that takes the credentials | Keep `captive_portal:` in `yaml/services/common.yaml` |
| `ota-native` | compose | `ota:` contains `- platform: esphome` | Native OTA (port 3232, used by Home Assistant) is the only update path; also enforced at validation time by `FINAL_VALIDATE_SCHEMA` in `components/openhvac_core/__init__.py` and checked at runtime by probation gate 1 | Restore the `ota:` block of `yaml/services/common.yaml` |
| `ota-native-port` | compose | The `esphome` OTA entry, if it sets `port:`, uses 3232 | The Home Assistant integration reaches the device on 3232 only | Set `port: 3232` or remove the key |
| `api-encryption` | compose | `api:` has `encryption:` | Without a key slot anyone on the LAN can control and flash the unit | Keep `api: encryption:` in `yaml/services/common.yaml` |
| `ota-lock-password` | compose | The `esphome` OTA entry has `password: ""` | Compiles the password path the OTA lock uses to refuse plain uploads on a keyed unit | Keep the empty password; never write one into the build |
| `no-web-server` | compose | No top-level `web_server:` | It would listen on the home network without authentication, including firmware upload | Remove it; the captive portal serves port 80 on the hotspot only |
| `partition-nvs-baseline`, `partition-nvs-shipped` | output | `yaml/board/partitions.csv` has an `nvs` row at `0x9000` / `0x5000`, the layout of devices in the field (constants `SHIPPED_NVS_OFFSET`, `SHIPPED_NVS_SIZE`) | An OTA does not rewrite an installed device's partition table; a build that expects NVS elsewhere reads an empty partition and the device forgets its Wi-Fi | Restore the row, or add a migration and change the constants deliberately |
| `partition-nvs-built` | output | The partition table ESPHome actually built has the same `nvs` offset and size as the baseline | The board's `partitions:` must point at the baseline file | Point the board YAML at `yaml/board/partitions.csv`; do not edit the nvs row |
| `sdkconfig` | output | The generated sdkconfig has `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`, `CONFIG_APP_ROLLBACK_ENABLE=y` and `CONFIG_ESP_TASK_WDT_PANIC=y` | Without bootloader rollback a crashing image bricks the device; without the watchdog panic a hung firmware never resets, so the probation never ends and never rolls back | Keep the two rollback options in the board's `sdkconfig_options`; do not override the watchdog panic |
| `ota-downgrade-protection` | output | `USE_OTA_DOWNGRADE_PROTECTION` is not defined in the generated `defines.h` | OpenHVAC accepts every OpenHVAC image on every board (revert, brand switch); the protection would silently refuse older images | Remove `enable_ota_downgrade_protection` from the `esp32: advanced:` block |
| `ota-rollback-define` | output | `USE_OTA_ROLLBACK` is defined | Without it ESPHome's HAL marks every new image valid at boot, which disables the OpenHVAC probation | `components/openhvac_core/__init__.py` must keep `cg.add_define("USE_OTA_ROLLBACK")` |
| `ota-rollback-hal` | output | ESPHome's `esp32/hal.cpp` marks the image valid only without `USE_OTA_ROLLBACK` | The define guard cannot see a changed HAL; a broken image would be committed at boot | Adapt `openhvac_core` to the new ESPHome, then prove a rollback on a bench board |
| `missing-input` | both | The files above exist | A guard that cannot read its input proves nothing | Run the full compile first |

Every failure is a `BuildGuardError` with this layout (shown for a moved NVS partition):

```text
[build guard: partition-nvs-built]
  WHAT: the built partition table has NVS at 0xA000/0x5000, the baseline has 0x9000/0x5000.
  WHY:  NVS holds the Wi-Fi credentials; an OTA to a build that moved it makes every device forget its network and, with no USB, need the factory jig.
  FIX:  make the board's 'partitions:' point at yaml/board/partitions.csv and do not edit the nvs row.
```

---

## 4. Constraints

| Constraint | Value |
| :--- | :--- |
| Dependencies | Python standard library only (AGENTS.md rule 1) |
| Cost | A few file reads and regular expressions; negligible next to a compile |
| Cache | The guards read files; they never write into the build tree, so ESPHome's build cache is unaffected |

## 5. Public API

```python
from toolchain.build_guards import BuildGuardError, run_yaml_guards, run_output_guards

run_yaml_guards("mitsubishi", "esp32_4mb")   # after compose_target() wrote the config
run_output_guards("mitsubishi")           # after a compile, before staging into dist/
```

Pure checks for tests and tools: `check_recovery_ap_and_portal(texts)`, `check_ota_platform(texts)`,
`check_nvs_partition(built_csv, baseline_csv)`, `check_sdkconfig(text)`, `check_defines(text)`.

## 6. Known Gaps & Future Improvements

- The YAML guards look at the package files, not at ESPHome's fully merged config; a package that overrides `wifi:` in an
  unusual way (anchors, `!extend`) is not seen. `esphome config` output could be parsed instead.
- The `-fstack-usage` post-build check (no frame over 512 B in `openhvac_core`) and a release gate that requires a passing
  rollback bench report are planned (see `checkpoint.md`), not implemented here.
