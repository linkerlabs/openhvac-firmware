"""ESP32 Binary Image Inspector and Descriptor Validator."""

import re
import struct
from pathlib import Path

MAGIC_ESP_APP_DESC = 0xABCD5432
MAGIC_OPENHVAC_DESC = 0x4F485643  # "OHVC" in ASCII
OPENHVAC_DESC_OFFSET_APP = 0x120  # fixed offset of the OpenHVAC descriptor in every app image
OPENHVAC_DESC_SIZE = 80
OPENHVAC_DESC_STRUCT_VERSION = 1


class DescriptorGuardError(RuntimeError):
    """The app image has no valid OpenHVAC descriptor at the fixed offset the device reads it from."""

try:
    from .brands import (
        get_available_brands,
        get_available_experimental_brands,
        get_brand_display_metadata,
    )
except ImportError:
    from toolchain.brands import (
        get_available_brands,
        get_available_experimental_brands,
        get_brand_display_metadata,
    )


def get_brand_profiles() -> list[tuple[str, str]]:
    """Dynamically resolves brand keys and names from brand YAML definitions."""
    profiles = []
    try:
        for b in get_available_brands():
            meta = get_brand_display_metadata(b)
            profiles.append((b, meta["brand_name"]))
    except Exception:
        pass
    return profiles


# Dynamic brand profiles derived from YAML definitions
BRAND_PROFILES = get_brand_profiles()


def check_fixed_offset_descriptor(data: bytes) -> str | None:
    """Mirror of the device check (is_descriptor_valid at OPENHVAC_DESC_OFFSET_APP). None = valid, else the reason.

    The firmware reads exactly these 80 bytes at 0x120 of the inactive slot and rejects the image if they are not a
    valid descriptor, so a build whose image fails this check could never be installed over the air.
    """
    end = OPENHVAC_DESC_OFFSET_APP + OPENHVAC_DESC_SIZE
    if len(data) < end:
        return f"image is {len(data)} bytes, shorter than the descriptor end (0x{end:X})"
    magic, struct_version, _hw_family, _flags, brand, version = struct.unpack(
        "<IBBH16s16s", data[OPENHVAC_DESC_OFFSET_APP : OPENHVAC_DESC_OFFSET_APP + 40]
    )
    if magic != MAGIC_OPENHVAC_DESC:
        return f"magic at 0x{OPENHVAC_DESC_OFFSET_APP:X} is 0x{magic:08X}, expected 0x{MAGIC_OPENHVAC_DESC:08X}"
    if struct_version != OPENHVAC_DESC_STRUCT_VERSION:
        return f"descriptor struct_version is {struct_version}, expected {OPENHVAC_DESC_STRUCT_VERSION}"
    if b"\x00" not in brand or brand[0] == 0:
        return "descriptor brand is empty or not NUL-terminated"
    if b"\x00" not in version:
        return "descriptor firmware_version is not NUL-terminated"
    return None


def verify_fixed_offset_descriptor(filepath: Path) -> None:
    """Raises DescriptorGuardError unless the app image carries a valid OpenHVAC descriptor at 0x120."""
    with open(filepath, "rb") as f:
        data = f.read(OPENHVAC_DESC_OFFSET_APP + OPENHVAC_DESC_SIZE)
    reason = check_fixed_offset_descriptor(data)
    if reason is not None:
        raise DescriptorGuardError(f"{filepath.name}: no valid OpenHVAC descriptor at 0x{OPENHVAC_DESC_OFFSET_APP:X}: {reason}")


def verify_descriptor_identity(filepath: Path, brand: str, version: str) -> None:
    """Raises DescriptorGuardError unless the image reports the brand and version it was built for."""
    with open(filepath, "rb") as f:
        f.seek(OPENHVAC_DESC_OFFSET_APP + 8)  # after magic, struct version, family and flags
        fields = f.read(32)
    found = tuple(fields[i:i + 16].split(b"\0")[0].decode("ascii", "replace") for i in (0, 16))
    if found != (brand, version):
        raise DescriptorGuardError(
            f"{filepath.name}: the image reports brand '{found[0]}' version '{found[1]}', built as '{brand}' '{version}'. "
            "A source file probably reads a build macro without including esphome/core/defines.h."
        )


def inspect_binary(filepath: Path) -> dict | None:
    """
    Parses both the low-level esp_app_desc_t structure and the high-level
    OpenHVAC firmware metadata embedded in the .rodata segment of an ESP32 binary.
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
    short_sha = sha_str[:8]

    # Check for structured OpenHVAC binary descriptor at fixed offset 0x120 or in .rodata
    desc_magic = struct.pack("<I", MAGIC_OPENHVAC_DESC)
    structured_desc = None

    # Fast direct check at known offset in ESP-IDF app image (offset + 256)
    fixed_desc_offset = offset + 256
    if len(data) >= fixed_desc_offset + 80:
        try:
            d_magic, d_sver, d_hw, d_flags, d_brand, d_ver, d_git, d_date, d_time = struct.unpack(
                "<IBBH16s16s16s12s12s", data[fixed_desc_offset : fixed_desc_offset + 80]
            )
            brand_str = clean_str(d_brand)
            ver_str = clean_str(d_ver)
            if (
                d_magic == MAGIC_OPENHVAC_DESC
                and d_sver == 1
                and brand_str
                and re.match(r"^[a-zA-Z0-9_-]+$", brand_str)
                and ver_str
                and re.match(r"^[0-9]+\.[0-9]+", ver_str)
            ):
                is_official = bool(d_flags & 0x0001)
                structured_desc = {
                    "brand": brand_str,
                    "version": ver_str,
                    "git_commit": clean_str(d_git),
                    "timestamp": f"{clean_str(d_date)} {clean_str(d_time)}".strip(),
                    "flags": d_flags,
                    "is_official": is_official,
                    "origin": "LinkerLabs Official Release" if is_official else "Community / DIY Build",
                }
        except Exception:
            pass

    if not structured_desc:
        search_pos = 0
        while True:
            desc_offset = data.find(desc_magic, search_pos)
            if desc_offset == -1 or len(data) < desc_offset + 80:
                break
            try:
                d_magic, d_sver, d_hw, d_flags, d_brand, d_ver, d_git, d_date, d_time = struct.unpack(
                    "<IBBH16s16s16s12s12s", data[desc_offset : desc_offset + 80]
                )
                brand_str = clean_str(d_brand)
                ver_str = clean_str(d_ver)
                if (
                    d_magic == MAGIC_OPENHVAC_DESC
                    and d_sver == 1
                    and brand_str
                    and re.match(r"^[a-zA-Z0-9_-]+$", brand_str)
                    and ver_str
                    and re.match(r"^[0-9]+\.[0-9]+", ver_str)
                ):
                    is_official = bool(d_flags & 0x0001)
                    structured_desc = {
                        "brand": brand_str,
                        "version": ver_str,
                        "git_commit": clean_str(d_git),
                        "timestamp": f"{clean_str(d_date)} {clean_str(d_time)}".strip(),
                        "flags": d_flags,
                        "is_official": is_official,
                        "origin": "LinkerLabs Official Release" if is_official else "Community / DIY Build",
                    }
                    break
            except Exception:
                pass
            search_pos = desc_offset + 4

    # 1. Resolve HVAC Brand Target from .rodata
    brand_key = "unknown"
    brand_name = "Unknown"
    if structured_desc and structured_desc["brand"] and structured_desc["brand"] != "unknown":
        brand_key = structured_desc["brand"]
        for b_key, b_name in get_brand_profiles():
            if b_key == brand_key:
                brand_name = b_name
                break
    else:
        # No descriptor: guess from strings. A name two integrations share ("Hisense") says nothing about which one it is.
        names = [get_brand_display_metadata(b)["brand_name"]
                 for b in get_available_brands() + get_available_experimental_brands()]
        for b_key, b_name in get_brand_profiles():
            if (names.count(b_name) == 1 and b_name.encode() in data) or f"openhvac-{b_key}".encode() in data:
                brand_key = b_key
                brand_name = b_name
                break

    # 2. Extract Firmware Version
    if structured_desc and structured_desc["version"] and structured_desc["version"] != "unknown":
        fw_ver = structured_desc["version"]
    else:
        m_ver = re.search(rb"Project\s+[a-z0-9_.]+\s+version\s+([0-9]+\.[0-9]+\.[0-9]+[^\x00\r\n]*)", data)
        if m_ver:
            fw_ver = m_ver.group(1).decode("utf-8", "replace").strip()
        else:
            m_fw_fallback = re.search(rb"(?:openhvac|version)[\s:]+([0-9]+\.[0-9]+\.[0-9]+(?:-[a-zA-Z0-9_\.]+)?)\b", data)
            if m_fw_fallback:
                fw_ver = m_fw_fallback.group(1).decode("utf-8", "replace").strip()
            else:
                m_semver = re.search(rb"\x00([0-9]+\.[0-9]+\.[0-9]+)\x00", data)
                fw_ver = m_semver.group(1).decode("utf-8", "replace").strip() if m_semver else "unknown"

    # 3. Extract Compile / Build Timestamp from .rodata
    if structured_desc and structured_desc["timestamp"]:
        build_timestamp = structured_desc["timestamp"]
    else:
        m_build_time = re.search(
            rb"\b(Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec)\s+[0-9]{1,2}\s+[0-9]{4}\s+[0-9]{2}:[0-9]{2}:[0-9]{2}\b",
            data,
        )
        if m_build_time:
            build_timestamp = m_build_time.group(0).decode("utf-8", "replace").strip()
        else:
            desc_date = clean_str(c_date)
            desc_time = clean_str(c_time)
            build_timestamp = f"{desc_date} {desc_time}".strip() or "unknown"

    # 4. Search for board hardware revision (Rainbow Table SKUs from board_variants.h)
    skus = re.findall(rb"OH-ESP32-R[0-9]+(?:-[A-Z0-9]+)?", data)
    if skus:
        unique_skus = sorted(list(set(s.decode("utf-8") for s in skus)))
        board_rev = f"Universal ({', '.join(unique_skus)})"
    else:
        m_rev = re.search(rb"openhvac\x00([0-9]+\.[0-9]+)\x00", data)
        board_rev = f"Rev {m_rev.group(1).decode('utf-8', 'replace')}" if m_rev else "unknown"

    # 5. Extract Git Commit & dirty tracking
    if structured_desc and structured_desc["git_commit"] and structured_desc["git_commit"] != "unknown":
        git_commit = structured_desc["git_commit"]
    else:
        m_commit = re.search(rb"\x00([0-9a-f]{7,10}(?:-[a-z0-9_]+)?)\x00", data)
        git_commit = m_commit.group(1).decode("utf-8", "replace").strip() if m_commit else None

    return {
        "file": str(filepath.name),
        "descriptor_offset": hex(offset),
        "brand": brand_key,
        "brand_name": brand_name,
        "firmware_version": fw_ver,
        "board_revision": board_rev,
        "build_timestamp": build_timestamp,
        "git_commit": git_commit,
        "build_origin": structured_desc.get("origin", "Community / DIY Build") if structured_desc else "Community / DIY Build",
        "is_official": structured_desc.get("is_official", False) if structured_desc else False,
        "esphome_core_version": core_ver,
        "idf_version": idf_str,
        "elf_sha256": sha_str,
        "short_sha": short_sha,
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
    brand_disp = info["brand_name"] if info.get("brand_name") != "Unknown" else info["brand"]
    print(f"  Brand Target     : {brand_disp}")
    print(f"  Firmware Version : {info['firmware_version']}")
    print(f"  Build Origin     : {info.get('build_origin', 'Community / DIY Build')}")
    print(f"  Board Revision   : {info['board_revision']}")
    if info.get("build_timestamp") and info["build_timestamp"] != "unknown":
        print(f"  Build Timestamp  : {info['build_timestamp']}")
    if info.get("git_commit"):
        print(f"  Git Tracking     : {info['git_commit']}")
    print(f"  ESPHome Core     : {info['esphome_core_version']}")
    print(f"  ESP-IDF Core     : {info['idf_version']}")
    print(f"  ELF SHA-256      : {info['elf_sha256']}")
    print(f"  Short SHA        : {info.get('short_sha', info['elf_sha256'][:8])}")
    print(f"  Header Offset    : {info['descriptor_offset']}")
    print("=" * 65 + "\n")
