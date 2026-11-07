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
)

CONFIGS_DIR = BUILD_DIR / "configs"
DEFAULT_PARTITION_SIZE = 0x4000  # 16 KB (4 pages of 4096 bytes)


def parse_simple_yaml_value(raw: str) -> Any:
    """Parses primitive scalar types from a YAML value string."""
    raw = raw.strip()
    # Strip inline comments if not inside quotes
    if "#" in raw and not (raw.startswith('"') and raw.endswith('"')):
        raw = raw.split("#")[0].strip()

    # Quoted string
    if (raw.startswith('"') and raw.endswith('"')) or (raw.startswith("'") and raw.endswith("'")):
        return raw[1:-1]

    # Boolean
    if raw.lower() in ("true", "yes", "on"):
        return True
    if raw.lower() in ("false", "no", "off"):
        return False

    # Integer (decimal or hex)
    if raw.startswith("0x") or raw.startswith("0X"):
        try:
            return int(raw, 16)
        except ValueError:
            pass
    if re.match(r"^-?\d+$", raw):
        try:
            return int(raw)
        except ValueError:
            pass

    # Float
    if re.match(r"^-?\d+\.\d+$", raw):
        try:
            return float(raw)
        except ValueError:
            pass

    return raw


def parse_nvs_yaml(yaml_path: Path) -> Tuple[str, List[Tuple[str, str, str, str]]]:
    """
    Parses a board NVS definition YAML file.
    Returns:
      (namespace, [(key, type, encoding, value), ...])
    """
    if not yaml_path.exists():
        raise FileNotFoundError(f"Board NVS configuration not found: {yaml_path}")

    namespace = "openhvac"
    entries: List[Tuple[str, str, str, str]] = []

    in_data_block = False

    with open(yaml_path, "r", encoding="utf-8") as f:
        for line in f:
            stripped = line.strip()
            if not stripped or stripped.startswith("#"):
                continue

            # Parse namespace
            if stripped.startswith("namespace:"):
                val = stripped.split(":", 1)[1].strip().split("#")[0].strip().strip('"').strip("'")
                if val:
                    namespace = val
                continue

            # Track data block
            if stripped.startswith("data:"):
                in_data_block = True
                continue

            if in_data_block:
                # Detect exit from indented data block
                if not line.startswith(" ") and not line.startswith("\t"):
                    in_data_block = False
                    continue

                if ":" in stripped:
                    k, v_str = stripped.split(":", 1)
                    key = k.strip()
                    if len(key) > 15:
                        raise ValueError(
                            f"NVS key '{key}' in {yaml_path.name} exceeds ESP-IDF maximum length of 15 characters (len={len(key)})"
                        )
                    val = parse_simple_yaml_value(v_str)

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
                        # Store floats as string representations for precision preservation
                        entries.append((key, "data", "string", str(val)))
                    else:
                        entries.append((key, "data", "string", str(val)))

    return namespace, entries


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
    Parses yaml/board/<board>_nvs.yaml, writes transient CSV, and calls
    esp_idf_nvs_partition_gen inside the Docker container.
    """
    nvs_yaml = BOARD_DIR / f"{board}_nvs.yaml"
    if not nvs_yaml.exists():
        raise FileNotFoundError(f"Board NVS definition missing: {nvs_yaml}")

    namespace, entries = parse_nvs_yaml(nvs_yaml)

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

    log_info(f"Generating factory NVS binary for '{board}' from {nvs_yaml.name}...")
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
