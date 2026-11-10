"""Artifacts collection, checksumming, and manifest generator."""

import hashlib
import json
import shutil
from datetime import (
    datetime,
    timezone,
)
from pathlib import Path

from .binary_inspector import inspect_binary
from .colors import (
    Colors,
    log_info,
    log_success,
    log_warn,
)
from .config import (
    BUILD_DIR,
    DEFAULT_APP_PARTITION_SIZE,
    DEFAULT_CAL_PARTITION_NAME,
    DIST_DIR,
    RELEASE_MANIFEST_FILE,
    RELEASE_MANIFEST_FILENAME,
    REPO_ROOT,
    get_app_name,
    get_available_boards,
    get_brand_binary_dir,
    get_brand_display_metadata,
    get_partition_offset,
    resolve_firmware_version,
)
from .memory_analyzer import (
    analyze_memory,
    print_memory_tile,
)
from .nvs_generator import generate_nvs_binary


def compute_sha256(filepath: Path) -> str:
    """Computes SHA-256 hash of a file."""
    sha256 = hashlib.sha256()
    with open(filepath, "rb") as f:
        while chunk := f.read(65536):
            sha256.update(chunk)
    return sha256.hexdigest()


def collect_brand_artifacts(brand: str, board: str, version: str, timestamp: str, duration_seconds: float = None) -> dict:
    """
    Finds compiled binaries for a brand/board and copies them into dist/<brand>/
    with fully qualified self-describing names.
    """
    brand_dist = DIST_DIR / brand
    brand_dist.mkdir(parents=True, exist_ok=True)

    binary_dir = get_brand_binary_dir(brand)
    app_name = get_app_name(brand)

    # Locate compiled factory and OTA binaries (supports standard, project-named, and ESPHome aliases)
    factory_candidates = [
        binary_dir / "firmware.factory.bin",
        binary_dir / f"{app_name}.factory.bin",
        binary_dir / "openhvac.factory.bin",
    ]
    ota_candidates = [
        binary_dir / "firmware.ota.bin",
        binary_dir / f"{app_name}.bin",
        binary_dir / "openhvac.bin",
    ]

    # Select the most recently compiled binary if multiple candidates exist
    factory_src = max((c for c in factory_candidates if c.exists()), key=lambda p: p.stat().st_mtime, default=None)
    ota_src = max((c for c in ota_candidates if c.exists()), key=lambda p: p.stat().st_mtime, default=None)

    if not factory_src or not ota_src:
        raise FileNotFoundError(f"Could not locate compiled binaries for {brand} in {binary_dir}")

    # Clean previous binary artifacts for this brand to keep dist/<brand>/ neat
    for old_bin in brand_dist.glob("*.bin"):
        try:
            old_bin.unlink()
        except Exception:
            pass

    # Fully qualified filenames (never generic firmware.factory.bin)
    factory_name = f"openhvac-{brand}-{board}-{version}-{timestamp}.factory.bin"
    ota_name = f"openhvac-{brand}-{board}-{version}-{timestamp}.ota.bin"
    nvs_name = f"openhvac-{board}.factory_nvs.bin"

    factory_dest = brand_dist / factory_name
    ota_dest = brand_dist / ota_name
    nvs_dest = brand_dist / nvs_name

    shutil.copy(factory_src, factory_dest)
    shutil.copy(ota_src, ota_dest)

    # Ensure hardware NVS binary is present and packaged into brand distribution
    nvs_global = DIST_DIR / nvs_name
    if not nvs_global.exists():
        try:
            generate_nvs_binary(board)
        except Exception:
            pass

    cal_offset_str = get_partition_offset(board, DEFAULT_CAL_PARTITION_NAME)
    cal_offset = int(cal_offset_str, 16) if cal_offset_str.startswith("0x") else int(cal_offset_str)

    if nvs_global.exists():
        shutil.copy2(nvs_global, nvs_dest)
        nvs_sha = compute_sha256(nvs_dest)
        nvs_size = nvs_dest.stat().st_size

        # Pre-splice factory NVS directly into factory.bin at offset 0xf000
        # This creates a 100% turnkey monolithic 0x0 factory image and eliminates esptool argument overlaps
        try:
            nvs_bytes = nvs_dest.read_bytes()
            factory_bytes = bytearray(factory_dest.read_bytes())
            if len(factory_bytes) > cal_offset + len(nvs_bytes):
                factory_bytes[cal_offset : cal_offset + len(nvs_bytes)] = nvs_bytes
                factory_dest.write_bytes(factory_bytes)
        except Exception as e:
            log_warn(f"Failed to pre-splice NVS into factory binary: {e}")
    else:
        nvs_sha = ""
        nvs_size = 0

    factory_sha = compute_sha256(factory_dest)
    ota_sha = compute_sha256(ota_dest)

    # Inspect embedded binary header to verify baked metadata
    embedded_desc = inspect_binary(factory_dest) or {}
    elf_sha = embedded_desc.get("elf_sha256", "")
    short_sha = elf_sha[:8].lower() if elf_sha else "unknown"

    cal_offset = cal_offset_str
    mem_analysis = analyze_memory(brand, board, ota_dest)

    # Critical Safety Gate: Ensure OTA binary fits inside target board's app partition slot
    app_part_limit = mem_analysis.get("app_partition_size_bytes") or DEFAULT_APP_PARTITION_SIZE
    ota_size = ota_dest.stat().st_size
    if ota_size > app_part_limit:
        raise ValueError(
            f"CRITICAL SAFETY VIOLATION: OTA binary size ({ota_size} bytes) exceeds "
            f"app partition '{mem_analysis.get('app_partition_name', 'ota_0')}' capacity ({app_part_limit} bytes)! "
            f"Flashing this image would brick or corrupt the device."
        )

    brand_meta = get_brand_display_metadata(brand)

    board_package = {
        "board": board,
        "hardware_revision": board,
        "display_name": brand_meta["display_name"],
        "protocol_port": brand_meta["protocol_port"],
        "firmware_version": version,
        "home_assistant_ota": {
            "filename": ota_name,
            "size_bytes": ota_size,
            "sha256": ota_sha,
            "elf_sha256": elf_sha,
            "short_sha": short_sha,
        },
        "factory_image": {
            "filename": factory_name,
            "flash_offset": "0x0",
            "size_bytes": factory_dest.stat().st_size,
            "sha256": factory_sha,
        },
        "nvs_image": {
            "filename": nvs_name,
            "flash_offset": cal_offset,
            "partition_name": "factory_cal",
            "size_bytes": nvs_size,
            "sha256": nvs_sha,
        },
        "memory_analysis": mem_analysis,
    }

    manifest_data = {
        "brand": brand,
        "brand_name": brand_meta["brand_name"],
        "display_name": brand_meta["display_name"],
        "protocol_port": brand_meta["protocol_port"],
        "board": board,
        "hardware_revision": board,
        "firmware_version": version,
        "build_timestamp": timestamp,
        "build_duration_seconds": duration_seconds,
        "generated_at": datetime.now(timezone.utc).isoformat(),
        "embedded_descriptor": embedded_desc,
        "memory_analysis": mem_analysis,
        "boards": {
            board: board_package,
        },
        "jig_provisioning": {
            "flash_layout": [
                {
                    "name": "factory_firmware",
                    "filename": factory_name,
                    "flash_offset": "0x0",
                    "size_bytes": factory_dest.stat().st_size,
                    "sha256": factory_sha,
                    "description": "Monolithic turnkey image (pre-spliced with hardware NVS at 0xf000)",
                },
            ],
            "standalone_nvs_update": {
                "name": "hardware_nvs",
                "filename": nvs_name,
                "flash_offset": cal_offset,
                "partition_name": "factory_cal",
                "size_bytes": nvs_size,
                "sha256": nvs_sha,
                "description": "Standalone NVS partition for bench calibration updates only",
            },
        },
        "home_assistant_ota": {
            "filename": ota_name,
            "size_bytes": ota_dest.stat().st_size,
            "sha256": ota_sha,
            "elf_sha256": elf_sha,
            "short_sha": short_sha,
        },
        "factory_image": {
            "filename": factory_name,
            "flash_offset": "0x0",
            "size_bytes": factory_dest.stat().st_size,
            "sha256": factory_sha,
        },
        "nvs_image": {
            "filename": nvs_name,
            "flash_offset": cal_offset,
            "partition_name": "factory_cal",
            "size_bytes": nvs_size,
            "sha256": nvs_sha,
        },
        "ota_image": {
            "filename": ota_name,
            "size_bytes": ota_dest.stat().st_size,
            "sha256": ota_sha,
            "elf_sha256": elf_sha,
            "short_sha": short_sha,
        },
    }

    # Write brand-level manifest.json
    with open(brand_dist / "manifest.json", "w", encoding="utf-8") as f:
        json.dump(manifest_data, f, indent=2)

    # Write brand-level SHA256SUMS.txt
    with open(brand_dist / "SHA256SUMS.txt", "w", encoding="utf-8") as f:
        f.write(f"{factory_sha}  {factory_name}\n")
        if nvs_sha:
            f.write(f"{nvs_sha}  {nvs_name}\n")
        f.write(f"{ota_sha}  {ota_name}\n")

    print_memory_tile(mem_analysis)

    return manifest_data


def write_global_release_manifest(brand_manifests: list[dict]):
    """
    Writes a combined release_manifest.json in dist/ listing all brands.
    Non-destructively merges newly compiled brand manifests into the existing release manifest,
    ensuring that independent brand releases do not wipe out other existing brand firmware records!
    """
    if not brand_manifests:
        return

    DIST_DIR.mkdir(parents=True, exist_ok=True)
    manifest_file = DIST_DIR / RELEASE_MANIFEST_FILENAME

    merged_brands = {}
    existing_board_revisions = []
    if manifest_file.exists():
        try:
            existing_data = json.loads(manifest_file.read_text(encoding="utf-8"))
            if isinstance(existing_data, dict):
                if "brands" in existing_data and isinstance(existing_data["brands"], dict):
                    merged_brands = dict(existing_data["brands"])
                if "board_revisions" in existing_data and isinstance(existing_data["board_revisions"], list):
                    existing_board_revisions = list(existing_data["board_revisions"])
        except Exception:
            merged_brands = {}

    for m in brand_manifests:
        b_name = m["brand"]
        if b_name in merged_brands and isinstance(merged_brands[b_name], dict):
            existing_entry = merged_brands[b_name]
            existing_boards = existing_entry.get("boards", {})
            new_boards = m.get("boards", {})
            merged_entry = dict(m)
            if existing_boards or new_boards:
                merged_entry["boards"] = {**existing_boards, **new_boards}
            merged_brands[b_name] = merged_entry
        else:
            merged_brands[b_name] = m

    # Non-destructively gather all board revisions
    all_boards_set = set(existing_board_revisions)
    for m in merged_brands.values():
        if "board" in m:
            all_boards_set.add(m["board"])
        if "hardware_revision" in m:
            all_boards_set.add(m["hardware_revision"])
        if "boards" in m and isinstance(m["boards"], dict):
            all_boards_set.update(m["boards"].keys())

    # Ensure all available board profiles in yaml/board are included
    try:
        for b in get_available_boards():
            all_boards_set.add(b)
    except Exception:
        pass

    global_manifest = {
        "version": resolve_firmware_version(),
        "generated_at": datetime.now(timezone.utc).isoformat(),
        "board_revisions": sorted(list(all_boards_set)),
        "brands": merged_brands,
    }

    with open(manifest_file, "w", encoding="utf-8") as f:
        json.dump(global_manifest, f, indent=2)

    # Global SHA256SUMS across all active brands
    with open(DIST_DIR / "SHA256SUMS.txt", "w", encoding="utf-8") as f:
        for b_name, m in sorted(merged_brands.items()):
            if "factory_image" in m and "sha256" in m["factory_image"]:
                f.write(f"{m['factory_image']['sha256']}  {m['brand']}/{m['factory_image']['filename']}\n")
            if m.get("nvs_image") and m["nvs_image"].get("sha256"):
                f.write(f"{m['nvs_image']['sha256']}  {m['brand']}/{m['nvs_image']['filename']}\n")
            if "ota_image" in m and "sha256" in m["ota_image"]:
                f.write(f"{m['ota_image']['sha256']}  {m['brand']}/{m['ota_image']['filename']}\n")

    print(f"\n{Colors.BOLD}============================================================{Colors.RESET}")
    print(f"{Colors.BOLD}Artifacts Exported to dist/{Colors.RESET}")
    print(f"{Colors.BOLD}============================================================{Colors.RESET}")
    for m in brand_manifests:
        f_img = m.get("factory_image") or {}
        f_size_kb = (f_img.get("size_bytes") or 0) / 1024
        print(f"\n  📁 {Colors.CYAN}dist/{m['brand']}/{Colors.RESET}")
        print(f"     * Factory: {Colors.GREEN}{f_img.get('filename', 'N/A')}{Colors.RESET} ({f_size_kb:.1f} KB @ 0x0)")
        if m.get("nvs_image") and m["nvs_image"].get("filename"):
            n_size_kb = (m["nvs_image"].get("size_bytes") or 0) / 1024
            print(f"     * NVS    : {Colors.GREEN}{m['nvs_image']['filename']}{Colors.RESET} ({n_size_kb:.1f} KB @ 0xf000)")
        ota_filename = (m.get("ota_image") or {}).get("filename", "N/A")
        print(f"     * OTA    : {Colors.GREEN}{ota_filename}{Colors.RESET}")
        print(f"     * Manifest: dist/{m['brand']}/manifest.json")
        desc = m.get("embedded_descriptor") or {}
        print(f"     * Embedded : {Colors.GREEN}Brand={desc.get('brand')} | Firmware=v{desc.get('firmware_version')} | Board={desc.get('board_revision')}{Colors.RESET} ({Colors.GRAY}ESPHome {desc.get('esphome_core_version')}, IDF {desc.get('idf_version')}{Colors.RESET})")

    print(f"\n  Global Release Manifest: {Colors.CYAN}{RELEASE_MANIFEST_FILE.relative_to(REPO_ROOT)}{Colors.RESET}")
    print(f"{Colors.BOLD}============================================================{Colors.RESET}\n")


def print_release_manifest_summary() -> int:
    """
    Displays a formatted status summary of dist/release_manifest.json
    and individual brand packages for Home Assistant OTA triage inspection.
    """
    manifest_path = DIST_DIR / RELEASE_MANIFEST_FILENAME
    if not manifest_path.exists():
        log_warn(f"No release manifest found at {manifest_path.name}.")
        print("Run 'python build.py --brand <brand>' or 'python build.py --release <bump>' to generate binaries and manifests.")
        return 1

    try:
        data = json.loads(manifest_path.read_text(encoding="utf-8"))
    except Exception as e:
        log_error(f"Malformed JSON in release manifest: {e}")
        return 1

    brands = data.get("brands", {})
    gen_time = data.get("generated_at", "unknown")

    print(f"\n{Colors.BOLD}{'=' * 68}{Colors.RESET}")
    print(f"{Colors.BOLD}OpenHVAC Fleet Release Manifest ({manifest_path.name}){Colors.RESET}")
    print(f"  Generated At   : {Colors.GRAY}{gen_time}{Colors.RESET}")
    print(f"  Active Brands  : {Colors.CYAN}{len(brands)} registered{Colors.RESET}")
    print(f"{Colors.BOLD}{'=' * 68}{Colors.RESET}\n")

    for brand_name, m in sorted(brands.items()):
        b_ver = m.get("firmware_version", "unknown")
        board = m.get("board", "rev1_0")
        f_img = m.get("factory_image") or {}
        ota_img = m.get("home_assistant_ota") or m.get("ota_image") or {}
        f_size_kb = (f_img.get("size_bytes") or 0) / 1024
        ota_size_kb = (ota_img.get("size_bytes") or 0) / 1024
        f_sha = (f_img.get("sha256") or "")[:8]
        ota_sha = (ota_img.get("sha256") or "")[:8]
        desc = m.get("embedded_descriptor") or {}

        boards_dict = m.get("boards", {})
        boards_label = f"(Board: {board})"
        if len(boards_dict) > 1:
            boards_label = f"(Boards: {', '.join(sorted(boards_dict.keys()))})"

        print(f"  📦 {Colors.BOLD}{Colors.GREEN}{brand_name.upper():<14}{Colors.RESET} [{Colors.CYAN}v{b_ver}{Colors.RESET}] {boards_label}")
        print(f"     • OTA Binary     : {ota_img.get('filename', 'N/A')} ({ota_size_kb:.1f} KB, sha256:{ota_sha}...)")
        print(f"     • Factory Image  : {f_img.get('filename', 'N/A')} ({f_size_kb:.1f} KB @ 0x0, sha256:{f_sha}...)")
        if m.get("nvs_image"):
            nvs = m["nvs_image"]
            nvs_kb = (nvs.get("size_bytes") or 0) / 1024
            print(f"     • Factory NVS    : {nvs.get('filename')} ({nvs_kb:.1f} KB @ {nvs.get('flash_offset', '0xf000')})")
        if desc:
            print(f"     • Baked Identity : {desc.get('brand_name', brand_name)} | v{desc.get('firmware_version')} | {desc.get('board_revision')}")
        print()

    print(f"{Colors.GRAY}Home Assistant custom integration consumes this manifest to triage brand-specific OTA updates.{Colors.RESET}\n")
    return 0
