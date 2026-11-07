"""ESP32 Binary Image Inspector and Descriptor Validator."""

import re
import struct
from pathlib import Path

MAGIC_ESP_APP_DESC = 0xABCD5432


def inspect_binary(filepath: Path) -> dict | None:
    """
    Parses both the low-level esp_app_desc_t structure and the high-level
    OpenHVAC firmware metadata embedded inside an ESP32 binary.
    """
    if not filepath.exists():
        return None

    with open(filepath, "rb") as f:
        data = f.read(0x60000)  # Search within the first 384KB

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

    # Low-level ESP-IDF application info
    low_proj = clean_str(proj)
    core_ver = clean_str(ver)
    idf_str = clean_str(idf_ver)
    sha_str = elf_sha.hex()

    # Search for embedded OpenHVAC high-level identity strings
    m_brand = re.search(rb"openhvac\.([a-z0-9_]+)", data)
    brand_found = m_brand.group(1).decode("utf-8", "replace") if m_brand else "unknown"

    # Search for firmware version
    m_ver = re.search(
        rb"openhvac\.[a-z0-9_]+ version ([0-9]+\.[0-9]+\.[0-9]+(?:-[a-zA-Z0-9_\.]+)?)|"
        rb"([0-9]+\.[0-9]+\.[0-9]+(?:-[a-zA-Z0-9_\.]+)?)\x00openhvac\.[a-z0-9_]+",
        data,
    )
    if m_ver:
        fw_ver = (m_ver.group(1) or m_ver.group(2)).decode("utf-8", "replace")
    else:
        m_fw_legacy = re.search(rb"([0-9]+\.[0-9]+\.[0-9]+(?:-[a-zA-Z0-9_\.]+)?)-(rev[0-9_]+|[0-9]+\.[0-9]+)", data)
        fw_ver = m_fw_legacy.group(1).decode("utf-8", "replace") if m_fw_legacy else "unknown"

    # Search for board hardware revision (Rainbow Table SKUs or legacy)
    skus = re.findall(rb"(OH-ESP32-R[0-9]+)", data)
    if skus:
        unique_skus = sorted(list(set(s.decode("utf-8") for s in skus)))
        board_rev = f"Universal ({', '.join(unique_skus)})"
    else:
        m_rev = re.search(rb"openhvac\x00([0-9]+\.[0-9]+)\x00", data)
        if m_rev:
            board_rev = m_rev.group(1).decode("utf-8", "replace")
        else:
            m_rev_legacy = re.search(rb"-(rev[0-9_]+|[0-9]+\.[0-9]+)", data)
            board_rev = m_rev_legacy.group(1).decode("utf-8", "replace") if m_rev_legacy else "unknown"

    # Search for Git commit & dirty tracking
    m_commit = re.search(rb"\x00([0-9a-f]{7,10}(?:-dirty)?)\x00", data)
    git_commit = m_commit.group(1).decode("utf-8", "replace") if m_commit else None

    return {
        "file": str(filepath.name),
        "descriptor_offset": hex(offset),
        "brand": brand_found,
        "firmware_version": fw_ver,
        "board_revision": board_rev,
        "git_commit": git_commit,
        "esphome_core_version": core_ver,
        "idf_version": idf_str,
        "elf_sha256": sha_str,
        "idf_project_name": low_proj,
    }


def print_binary_info(filepath: Path):
    """Prints a clear, human-readable summary of the binary's embedded identity."""
    info = inspect_binary(filepath)
    if not info:
        print(f"Error: No ESP32 App Descriptor found in {filepath.name}")
        return

    print("\n" + "=" * 65)
    print(f"ESP32 Embedded Binary Descriptor ({info['file']})")
    print("=" * 65)
    print(f"  Brand Target     : {info['brand']}")
    print(f"  Firmware Version : {info['firmware_version']}")
    print(f"  Board Revision   : {info['board_revision']}")
    if info.get("git_commit"):
        print(f"  Git Tracking     : {info['git_commit']}")
    print(f"  ESPHome Core     : {info['esphome_core_version']}")
    print(f"  ESP-IDF Core     : {info['idf_version']}")
    print(f"  ELF SHA-256      : {info['elf_sha256']}")
    print(f"  Header Offset    : {info['descriptor_offset']}")
    print("=" * 65 + "\n")
