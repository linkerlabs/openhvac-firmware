"""Build guards that protect the no-USB update and recovery paths of the dongle.

The device has no USB port: native OTA (port 3232), the Wi-Fi setup hotspot with its captive portal, the NVS partition that
holds the Wi-Fi credentials and the bootloader's app rollback are all that stand between a bad release and the factory
jig. Each guard below turns one of those assumptions into a build failure. Every message says WHAT broke, WHY it matters
for a device without USB, and HOW to fix it. The full list is documented in docs/indepth/build_guards.md.

Stdlib only. The checks are pure functions over text so they are unit-tested with good and bad fixtures
(tests/test_build_guards.py); `run_yaml_guards` and `run_output_guards` read the real files.
"""

from __future__ import annotations

import re
from pathlib import Path
from typing import (
    Iterable,
    Sequence,
)

from .config import (
    BOARD_DIR,
    CONFIGS_DIR,
    REPO_ROOT,
    get_brand_build_dir,
    resolve_brand_file,
)

BASELINE_PARTITIONS = BOARD_DIR / "partitions.csv"

# The NVS partition of every device in the field. Credentials (Wi-Fi, calibration overrides, recipes) live there; a build
# that moves or resizes it makes an OTA-updated device lose them. Change these constants only together with a migration.
SHIPPED_NVS_OFFSET = 0x9000
SHIPPED_NVS_SIZE = 0x5000

REQUIRED_OTA_PORT = 3232


class BuildGuardError(RuntimeError):
    """A build guard failed: the build must not produce (or ship) this firmware."""


def _fail(guard: str, what: str, why: str, how: str) -> BuildGuardError:
    return BuildGuardError(f"[build guard: {guard}]\n  WHAT: {what}\n  WHY:  {why}\n  FIX:  {how}")


# ------------------------------------------------------------------------------
# Tiny YAML helpers (no PyYAML: the toolchain is standard library only)
# ------------------------------------------------------------------------------

def _is_content(line: str) -> bool:
    stripped = line.strip()
    return bool(stripped) and not stripped.startswith("#")


def top_level_block(yaml_text: str, key: str) -> list[str] | None:
    """Lines belonging to the top-level `key:` of one YAML text, or None when the key is absent (or only commented out)."""
    lines = yaml_text.splitlines()
    for index, line in enumerate(lines):
        if re.match(rf"^{re.escape(key)}\s*:", line):
            block: list[str] = []
            for follower in lines[index + 1:]:
                if _is_content(follower) and not follower[0].isspace():
                    break
                block.append(follower)
            inline = line.split(":", 1)[1].strip()
            if inline and not inline.startswith("#"):
                block.insert(0, "  " + inline)
            return block
    return None


def _first_block(yaml_texts: Iterable[str], key: str) -> list[str] | None:
    for text in yaml_texts:
        block = top_level_block(text, key)
        if block is not None:
            return block
    return None


def _has_child_key(block: Sequence[str], child: str) -> bool:
    return any(_is_content(line) and re.match(rf"^\s+{re.escape(child)}\s*:", line) for line in block)


# ------------------------------------------------------------------------------
# Guards over the composed YAML (the package files the target config includes)
# ------------------------------------------------------------------------------

def check_recovery_ap_and_portal(yaml_texts: Sequence[str]) -> None:
    """The setup hotspot (`wifi: ap:`) and `captive_portal:` must survive composition."""
    wifi_block = _first_block(yaml_texts, "wifi")
    if wifi_block is None or not _has_child_key(wifi_block, "ap"):
        raise _fail(
            "wifi-recovery-ap",
            "the composed configuration has no 'wifi: ap:' block (the setup hotspot).",
            "when the router changes or the password is wrong, the hotspot and its captive portal are the only way to give "
            "a USB-less dongle new Wi-Fi credentials; without them the user needs the factory jig.",
            "keep 'wifi:' with an 'ap:' child in yaml/services/common.yaml (and do not override it in a board or brand file).",
        )
    if _first_block(yaml_texts, "captive_portal") is None:
        raise _fail(
            "wifi-recovery-portal",
            "the composed configuration has no 'captive_portal:' component.",
            "the setup hotspot is useless without the captive portal: nobody could enter new Wi-Fi credentials, and the "
            "dongle has no USB to fall back on.",
            "keep the top-level 'captive_portal:' entry in yaml/services/common.yaml.",
        )


def check_ota_platform(yaml_texts: Sequence[str]) -> None:
    """The composed configuration must contain `ota: - platform: esphome` (port 3232)."""
    ota_block = _first_block(yaml_texts, "ota")
    entries: list[list[str]] = []
    if ota_block is not None:
        for line in ota_block:
            if re.match(r"^\s*-\s", line) and _is_content(line):
                entries.append([line])
            elif entries and _is_content(line):
                entries[-1].append(line)
    esphome_entries = [e for e in entries if any(re.search(r"platform\s*:\s*esphome\s*(#.*)?$", ln) for ln in e)]
    if not esphome_entries:
        raise _fail(
            "ota-native",
            "the composed configuration has no 'ota: - platform: esphome' entry.",
            "native OTA on port 3232 is the only update path of the dongle (Home Assistant uses it); a firmware without "
            "it can never be updated again and needs the factory jig.",
            "restore the 'ota:' block with '- platform: esphome' and 'port: 3232' in yaml/services/common.yaml.",
        )
    for entry in esphome_entries:
        for line in entry:
            match = re.search(r"port\s*:\s*(\d+)", line)
            if match and int(match.group(1)) != REQUIRED_OTA_PORT:
                raise _fail(
                    "ota-native-port",
                    f"native OTA is configured on port {match.group(1)}, not {REQUIRED_OTA_PORT}.",
                    "the Home Assistant integration and the update tooling reach the dongle on port 3232 only.",
                    f"set 'port: {REQUIRED_OTA_PORT}' for the esphome OTA platform.",
                )


def check_lan_attack_surface(yaml_texts: Sequence[str]) -> None:
    """API encryption on, the OTA password path compiled in, and no `web_server:` component."""
    api_block = _first_block(yaml_texts, "api")
    if api_block is None or not _has_child_key(api_block, "encryption"):
        raise _fail(
            "api-encryption",
            "the composed configuration has no 'api: encryption:'.",
            "without it anyone on the network can control the unit and flash it.",
            "keep 'encryption:' (without a key) under 'api:' in yaml/services/common.yaml.",
        )
    ota_block = _first_block(yaml_texts, "ota") or []
    if not any(_is_content(line) and re.match(r'^\s+password\s*:\s*""\s*(#.*)?$', line) for line in ota_block):
        raise _fail(
            "ota-lock-password",
            "the esphome OTA platform has no 'password: \"\"'.",
            "openhvac_core refuses plain uploads on a keyed unit by setting a password at run time; this compiles that path. "
            "A password written in the build would instead be shared by every unit.",
            "keep 'password: \"\"' on '- platform: esphome' in yaml/services/common.yaml.",
        )
    if _first_block(yaml_texts, "web_server") is not None:
        raise _fail(
            "no-web-server",
            "the composed configuration has a 'web_server:' component.",
            "it listens on the home network without authentication: entity controls and firmware upload, past the OTA lock.",
            "remove 'web_server:'; the captive portal serves port 80 on the setup hotspot only.",
        )


# ------------------------------------------------------------------------------
# Guards over the build output
# ------------------------------------------------------------------------------

def parse_partition_table(csv_text: str) -> dict[str, tuple[int, int]]:
    """{name: (offset, size)} from an ESP-IDF partition table CSV."""
    table: dict[str, tuple[int, int]] = {}
    for line in csv_text.splitlines():
        stripped = line.split("#", 1)[0].strip()
        if not stripped:
            continue
        cells = [cell.strip() for cell in stripped.split(",")]
        if len(cells) < 5:
            continue
        try:
            table[cells[0]] = (int(cells[3], 0), int(cells[4], 0))
        except ValueError:
            continue
    return table


def check_nvs_partition(built_csv_text: str, baseline_csv_text: str) -> None:
    """The NVS partition must sit at the baseline offset/size (which in turn is the one shipped devices use)."""
    built = parse_partition_table(built_csv_text).get("nvs")
    baseline = parse_partition_table(baseline_csv_text).get("nvs")
    if baseline is None:
        raise _fail(
            "partition-nvs-baseline",
            "the baseline partition table (yaml/board/partitions.csv) has no 'nvs' partition.",
            "the baseline defines where shipped devices keep their Wi-Fi credentials.",
            "restore the 'nvs' row in yaml/board/partitions.csv.",
        )
    if baseline != (SHIPPED_NVS_OFFSET, SHIPPED_NVS_SIZE):
        raise _fail(
            "partition-nvs-shipped",
            f"yaml/board/partitions.csv puts NVS at 0x{baseline[0]:X}/0x{baseline[1]:X}, but devices in the field use "
            f"0x{SHIPPED_NVS_OFFSET:X}/0x{SHIPPED_NVS_SIZE:X}.",
            "an OTA does not rewrite the partition table of an installed device; a firmware that expects NVS elsewhere "
            "would read an empty partition and lose the Wi-Fi credentials.",
            "restore the shipped NVS row, or add a migration and update SHIPPED_NVS_OFFSET / SHIPPED_NVS_SIZE in "
            "toolchain/build_guards.py deliberately.",
        )
    if built != baseline:
        shown = "missing" if built is None else f"0x{built[0]:X}/0x{built[1]:X}"
        raise _fail(
            "partition-nvs-built",
            f"the built partition table has NVS at {shown}, the baseline has 0x{baseline[0]:X}/0x{baseline[1]:X}.",
            "NVS holds the Wi-Fi credentials; an OTA to a build that moved it makes every device forget its network "
            "and, with no USB, need the factory jig.",
            "make the board's 'partitions:' point at yaml/board/partitions.csv and do not edit the nvs row.",
        )


def _sdkconfig_values(text: str) -> dict[str, str]:
    values: dict[str, str] = {}
    for line in text.splitlines():
        match = re.match(r"^(CONFIG_[A-Z0-9_]+)=(.*)$", line.strip())
        if match:
            values[match.group(1)] = match.group(2)
    return values


_REQUIRED_SDKCONFIG = (
    (
        "CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE",
        "the bootloader would not roll a failed OTA image back; a firmware that crashes before the probation ends "
        "would brick a device that has no USB.",
        "keep 'CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE: \"y\"' under esp32: framework: sdkconfig_options in the board YAML.",
    ),
    (
        "CONFIG_APP_ROLLBACK_ENABLE",
        "the application side of the rollback would be off, so images could not be marked valid or invalid.",
        "keep 'CONFIG_APP_ROLLBACK_ENABLE: \"y\"' under esp32: framework: sdkconfig_options in the board YAML.",
    ),
    (
        "CONFIG_ESP_TASK_WDT_PANIC",
        "a hung main loop would only log a watchdog warning instead of resetting; the OTA probation then never ends and "
        "the rollback never happens.",
        "do not disable the task watchdog panic (ESPHome sets it; do not override CONFIG_ESP_TASK_WDT_PANIC).",
    ),
)


def check_sdkconfig(sdkconfig_text: str) -> None:
    """Rollback and the task watchdog panic must be on in the generated sdkconfig."""
    values = _sdkconfig_values(sdkconfig_text)
    for key, why, how in _REQUIRED_SDKCONFIG:
        if values.get(key) != "y":
            state = values.get(key, "not set")
            raise _fail("sdkconfig", f"{key} is '{state}' in the generated sdkconfig (must be y).", why, how)


def check_defines(defines_h_text: str) -> None:
    """ESPHome's OTA downgrade protection must be off; the rollback define the probation relies on must be present."""
    defined = set(re.findall(r"^\s*#define\s+(USE_OTA_[A-Z_]+)", defines_h_text, re.MULTILINE))
    if "USE_OTA_DOWNGRADE_PROTECTION" in defined:
        raise _fail(
            "ota-downgrade-protection",
            "ESPHome's OTA downgrade protection (USE_OTA_DOWNGRADE_PROTECTION) is enabled.",
            "OpenHVAC must accept every OpenHVAC image on every board (revert, brand switch, older builds); with the "
            "protection on, the device would silently refuse older images and the revert path would break.",
            "remove 'enable_ota_downgrade_protection' from the esp32: advanced: block.",
        )
    if "USE_OTA_ROLLBACK" not in defined:
        raise _fail(
            "ota-rollback-define",
            "USE_OTA_ROLLBACK is not defined in the generated defines.h.",
            "without it ESPHome's HAL marks every new image valid at boot, which disables the whole OTA probation "
            "(a broken image would be committed instead of rolled back).",
            "components/openhvac_core/__init__.py must call cg.add_define('USE_OTA_ROLLBACK') on ESP32; do not remove it.",
        )


def check_hal_rollback(hal_text: str) -> None:
    """ESPHome's HAL must still skip 'mark this image valid' at boot when USE_OTA_ROLLBACK is defined."""
    code = re.sub(r"//[^\n]*", "", hal_text)
    calls = len(re.findall(r"esp_ota_mark_app_valid_cancel_rollback\s*\(", code))
    held_back = len(re.findall(
        r"#ifndef\s+USE_OTA_ROLLBACK\s+esp_ota_mark_app_valid_cancel_rollback\s*\(\s*\)\s*;\s*#endif", code))
    if not held_back or calls != held_back:
        raise _fail(
            "ota-rollback-hal",
            "ESPHome's esp32/hal.cpp no longer holds back marking the image valid behind USE_OTA_ROLLBACK.",
            "a broken image could be committed at boot instead of rolled back, and the defines guard would not notice.",
            "read how this ESPHome version handles rollback, adapt openhvac_core, then update this guard and prove on a "
            "bench board that a bad image rolls back.",
        )


# ------------------------------------------------------------------------------
# Runners
# ------------------------------------------------------------------------------

def _read(path: Path, what: str) -> str:
    if not path.is_file():
        raise _fail(
            "missing-input",
            f"{what} not found at {path}.",
            "a guard that cannot read its input cannot prove the recovery paths are intact.",
            "run the full compile first (the guard reads the files the build generated).",
        )
    return path.read_text(encoding="utf-8", errors="replace")


def run_yaml_guards(brand: str, board: str) -> None:
    """Check the package files the composed target includes (board, services, core, brand)."""
    brand_file, _ = resolve_brand_file(brand)
    texts = [
        _read(CONFIGS_DIR / f"board_{board}.yaml", "sanitized board YAML"),
        _read(REPO_ROOT / "yaml" / "services" / "common.yaml", "yaml/services/common.yaml"),
        _read(REPO_ROOT / "yaml" / "services" / "core.yaml", "yaml/services/core.yaml"),
        _read(Path(brand_file), f"brand YAML of '{brand}'"),
    ]
    check_recovery_ap_and_portal(texts)
    check_ota_platform(texts)
    check_lan_attack_surface(texts)


def run_output_guards(brand: str) -> None:
    """Check what ESPHome generated for `brand`: sdkconfig, defines.h, the HAL and the partition table."""
    build_dir = get_brand_build_dir(brand)
    sdkconfigs = sorted(p for p in build_dir.glob("sdkconfig.*") if not p.name.endswith(".esphomeinternal"))
    if not sdkconfigs:
        raise _fail(
            "missing-input",
            f"no generated sdkconfig found in {build_dir}.",
            "a guard that cannot read its input cannot prove rollback is enabled.",
            "run the full compile first.",
        )
    check_sdkconfig(_read(sdkconfigs[0], "generated sdkconfig"))
    check_defines(_read(build_dir / "src" / "esphome" / "core" / "defines.h", "generated defines.h"))
    check_hal_rollback(_read(build_dir / "src" / "esphome" / "components" / "esp32" / "hal.cpp", "ESPHome esp32/hal.cpp"))
    check_nvs_partition(
        _read(build_dir / "partitions.csv", "built partition table"),
        _read(BASELINE_PARTITIONS, "baseline partition table"),
    )
