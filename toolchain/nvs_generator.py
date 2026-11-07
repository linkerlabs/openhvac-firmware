#!/usr/bin/env python3
"""
OpenHVAC Toolchain: Hardware NVS Binary Generator
Translates yaml/board/<board>_nvs.yaml into an Espressif-compliant NVS partition binary
using the native esp_idf_nvs_partition_gen tool inside the ESPHome Docker container.

Zero external pip dependencies.
"""

import csv
import re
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


def build_nvs_entries(nvs_data: Dict[str, Any]) -> List[Tuple[str, str, str, str]]:
    """Encodes dynamic openhvac_nvs dictionary into Espressif CSV entry tuples."""
    entries: List[Tuple[str, str, str, str]] = []
    for key, val in nvs_data.items():
        if len(key) > 15:
            raise ValueError(
                f"NVS key '{key}' exceeds ESP-IDF maximum length of 15 characters (len={len(key)})"
            )

        # Infer Espressif CSV types: key, type, encoding, value
        if isinstance(val, bool):
            entries.append((key, "data", "u8", "1" if val else "0"))
        elif isinstance(val, int):
            if 0 <= val <= 255:
                entries.append((key, "data", "u8", str(val)))
            elif 0 <= val <= 65535:
                entries.append((key, "data", "u16", str(val)))
            elif 0 <= val <= 4294967295:
                entries.append((key, "data", "u32", str(val)))
            elif -128 <= val <= 127:
                entries.append((key, "data", "i8", str(val)))
            elif -32768 <= val <= 32767:
                entries.append((key, "data", "i16", str(val)))
            else:
                entries.append((key, "data", "i32", str(val)))
        elif isinstance(val, float):
            entries.append((key, "data", "string", str(val)))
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
) -> Path:
    """
    Parses openhvac_nvs from yaml/board/<board>.yaml, writes transient CSV, and calls
    esp_idf_nvs_partition_gen inside the Docker container.
    """
    nvs_data, _, _ = load_board_profile(board)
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
    return output_bin


if __name__ == "__main__":
    target_board = sys.argv[1] if len(sys.argv) > 1 else "rev1_0"
    try:
        generate_nvs_binary(target_board)
    except Exception as ex:
        log_error(str(ex))
        sys.exit(1)
