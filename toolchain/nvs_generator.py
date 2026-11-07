#!/usr/bin/env python3
"""
OpenHVAC Toolchain: Hardware NVS Binary Generator
Translates yaml/board/<board>_nvs.yaml into an Espressif-compliant NVS partition binary
using the native esp_idf_nvs_partition_gen tool inside the ESPHome Docker container.

Zero external pip dependencies.
"""

import csv
import datetime
import re
import struct
import subprocess
import sys
from pathlib import Path
from typing import Any, Dict, List, Tuple

from .colors import Colors, log_error, log_info, log_success, log_warn
from .config import (
    BOARD_DIR,
    BUILD_DIR,
    CACHE_VOLUME_NAME,
    DEFAULT_DOCKER_IMAGE,
    DEFAULT_ESPHOME_TAG,
    DIST_DIR,
    REPO_ROOT,
    load_board_profile,
)

CONFIGS_DIR = BUILD_DIR / "configs"
DEFAULT_PARTITION_SIZE = 0x4000  # 16 KB (4 pages of 4096 bytes)


# Canonical NVS specification: (key, encoding, type_caster)
CANONICAL_NVS_SPEC = [
    ("board_name", "string", str),
    ("board_rev_major", "u8", int),
    ("board_rev_minor", "u8", int),
    ("hw_variant", "u8", int),
    ("mfg_year", "u8", int),
    ("mfg_week", "u8", int),
    ("identity_crc", "u16", int),
    ("cal_vref", "u16", int),
    ("cal_divider", "u16", int),
    ("mfg_batch", "string", str),
    ("schema_version", "u8", int),
]


def crc16_ccitt(data: bytes, initial: int = 0xFFFF) -> int:
    """Calculates standard CRC-16-CCITT (polynomial 0x1021)."""
    crc = initial
    for byte in data:
        crc ^= (byte << 8)
        for _ in range(8):
            if crc & 0x8000:
                crc = ((crc << 1) ^ 0x1021) & 0xFFFF
            else:
                crc = (crc << 1) & 0xFFFF
    return crc


def build_nvs_entries(nvs_data: Dict[str, Any]) -> List[Tuple[str, str, str, str]]:
    """Encodes canonical hardware NVS dictionary into Espressif CSV entry tuples."""
    entries: List[Tuple[str, str, str, str]] = []
    
    # Process strictly canonical physical identity fields
    for key, enc, caster in CANONICAL_NVS_SPEC:
        if key in nvs_data:
            val = caster(nvs_data[key])
            entries.append((key, "data", enc, str(val)))

    # Process any optional user-defined custom hardware keys
    spec_keys = {spec[0] for spec in CANONICAL_NVS_SPEC}
    for key, val in nvs_data.items():
        if key in spec_keys or key in ("board_rev", "boardRev", "board_version", "hw_rev"):
            continue
        if len(key) > 15:
            raise ValueError(
                f"NVS key '{key}' exceeds ESP-IDF maximum length of 15 characters (len={len(key)})"
            )
        if isinstance(val, bool):
            entries.append((key, "data", "u8", "1" if val else "0"))
        elif isinstance(val, int):
            if 0 <= val <= 255:
                entries.append((key, "data", "u8", str(val)))
            elif 0 <= val <= 65535:
                entries.append((key, "data", "u16", str(val)))
            else:
                entries.append((key, "data", "u32", str(val)))
        else:
            entries.append((key, "data", "string", str(val)))

    return entries


def write_nvs_csv(namespace: str, entries: List[Tuple[str, str, str, str]], csv_path: Path) -> None:
    """Writes Espressif nvs_partition_gen format CSV file."""
    csv_path.parent.mkdir(parents=True, exist_ok=True)
    with open(csv_path, "w", newline="", encoding="utf-8") as f:
        writer = csv.writer(f)
        writer.writerow(["key", "type", "encoding", "value"])
        writer.writerow([namespace, "namespace", "", ""])
        for row in entries:
            writer.writerow(row)


def generate_nvs_binary(
    board: str,
    output_bin: Path = None,
    partition_size: int = DEFAULT_PARTITION_SIZE,
    tag: str = DEFAULT_ESPHOME_TAG,
    hw_variant: int = 0,
    mfg_year: int = None,
    mfg_week: int = None,
) -> Path:
    """
    Parses openhvac_nvs from yaml/board/<board>.yaml, calculates identity CRC-16,
    writes transient CSV, and calls esp_idf_nvs_partition_gen inside Docker.
    """
    nvs_data, _, _ = load_board_profile(board)

    # Auto-resolve ISO manufacturing date code
    now = datetime.datetime.now()
    year = mfg_year if mfg_year is not None else (now.year % 100)
    week = mfg_week if mfg_week is not None else now.isocalendar()[1]
    variant = int(nvs_data.get("hw_variant", hw_variant))
    major = int(nvs_data.get("board_rev_major", 1))
    minor = int(nvs_data.get("board_rev_minor", 0))
    schema = int(nvs_data.get("schema_version", 1))

    # 10-Byte Identity Payload: Magic(4) + Major(1) + Minor(1) + Variant(1) + Year(1) + Week(1) + Schema(1)
    payload = struct.pack("<IBBBBBB", 0x48564143, major, minor, variant, year, week, schema)
    identity_crc = crc16_ccitt(payload)

    nvs_data["hw_variant"] = variant
    nvs_data["mfg_year"] = year
    nvs_data["mfg_week"] = week
    nvs_data["schema_version"] = schema
    nvs_data["identity_crc"] = identity_crc
    nvs_data["mfg_batch"] = f"20{year:02d}-W{week:02d}"

    # Full 12-Byte eFuse BLK3 Hex String
    efuse_bytes = payload + struct.pack("<H", identity_crc)
    efuse_hex = efuse_bytes.hex()

    namespace = "openhvac"
    entries = build_nvs_entries(nvs_data)

    CONFIGS_DIR.mkdir(parents=True, exist_ok=True)
    transient_csv = CONFIGS_DIR / f"{board}_nvs.csv"
    write_nvs_csv(namespace, entries, transient_csv)

    if output_bin is None:
        DIST_DIR.mkdir(parents=True, exist_ok=True)
        output_bin = DIST_DIR / f"openhvac-{board}.factory_nvs.bin"
    else:
        output_bin.parent.mkdir(parents=True, exist_ok=True)

    # Relative paths mapped to /config inside the container
    csv_rel = transient_csv.relative_to(REPO_ROOT).as_posix()
    bin_rel = output_bin.relative_to(REPO_ROOT).as_posix()

    docker_image = f"{DEFAULT_DOCKER_IMAGE}:{tag}"
    # Use the cached ESP-IDF virtualenv python inside the Docker container
    idf_python = "/cache/idf/penvs/5.5.6/bin/python"

    cmd = [
        "docker", "run", "--rm",
        "-v", f"{REPO_ROOT}:/config",
        "-v", f"{CACHE_VOLUME_NAME}:/cache",
        "-w", "/config",
        "--entrypoint", idf_python,
        docker_image,
        "-m", "esp_idf_nvs_partition_gen",
        "generate",
        csv_rel,
        bin_rel,
        hex(partition_size),
    ]

    log_info(f"Generating factory NVS binary for '{board}' (yaml/board/{board}.yaml)...")
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        log_error(f"Failed to generate NVS partition binary!\n{proc.stderr.strip() or proc.stdout.strip()}")
        raise RuntimeError("NVS partition generator failed")

    bin_size = output_bin.stat().st_size
    log_success(f"Generated {output_bin.name} ({bin_size} bytes, namespace: '{namespace}', keys: {len(entries)})")
    log_info(f"Silicon Identity: Major={major}, Minor={minor}, Variant={variant}, Batch=20{year:02d}-W{week:02d}, Schema=v{schema}")
    log_info(f"Identity CRC-16 : 0x{identity_crc:04X}")
    log_info(f"Jig eFuse Cmd   : espefuse.py burn_block_data --offset 0 EFUSE_BLK3 {efuse_hex}")
    return output_bin


if __name__ == "__main__":
    target_board = sys.argv[1] if len(sys.argv) > 1 else "rev1_0"
    try:
        generate_nvs_binary(target_board)
    except Exception as ex:
        log_error(str(ex))
        sys.exit(1)
