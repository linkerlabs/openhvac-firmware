"""ESP32 Binary Image Inspector and Descriptor Validator."""

import struct
from pathlib import Path

MAGIC_ESP_APP_DESC = 0xABCD5432


def inspect_binary(filepath: Path) -> dict | None:
    """
    Parses the standard esp_app_desc_t structure from an ESP32 binary.
    Returns metadata dictionary or None if magic word is not found.
    """
    if not filepath.exists():
        return None

    with open(filepath, "rb") as f:
        data = f.read(0x40000)  # Search within the first 256KB

    magic_bytes = struct.pack("<I", MAGIC_ESP_APP_DESC)
    offset = data.find(magic_bytes)

    if offset == -1:
        return None

    desc_bytes = data[offset : offset + 176]
    if len(desc_bytes) < 176:
        return None

    magic, sec_ver, r1, r2, ver, proj, c_time, c_date, idf_ver, elf_sha = struct.unpack(
        "<IIII32s32s16s16s32s32s", desc_bytes
    )

    clean_str = lambda b: b.split(b"\x00")[0].decode("utf-8", "replace").strip()

    return {
        "file": str(filepath.name),
        "descriptor_offset": hex(offset),
        "project_name": clean_str(proj),
        "version": clean_str(ver),
        "compile_time": clean_str(c_time),
        "compile_date": clean_str(c_date),
        "idf_version": clean_str(idf_ver),
        "elf_sha256": elf_sha.hex(),
    }


def print_binary_info(filepath: Path):
    """Prints a human-readable summary of the binary's embedded header."""
    info = inspect_binary(filepath)
    if not info:
        print(f"Error: No ESP32 App Descriptor found in {filepath.name}")
        return

    print("\n" + "=" * 60)
    print(f"ESP32 Embedded Binary Descriptor ({info['file']})")
    print("=" * 60)
    print(f"  Project Name   : {info['project_name']}")
    print(f"  App Version    : {info['version']}")
    print(f"  Build Date/Time: {info['compile_date']} {info['compile_time']}")
    print(f"  ESP-IDF Ver    : {info['idf_version']}")
    print(f"  ELF SHA-256    : {info['elf_sha256']}")
    print(f"  Header Offset  : {info['descriptor_offset']}")
    print("=" * 60 + "\n")
