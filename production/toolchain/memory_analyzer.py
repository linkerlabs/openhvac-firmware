"""
OpenHVAC Toolchain: Memory & Flash Partition Analyzer
Extracts linker memory statistics (RAM, DRAM, IRAM, Flash Code/Data) and partition table
utilization from ESP-IDF build artifacts (esp_idf_size.json, partitions.csv).

Zero external pip dependencies.
"""

import json
from pathlib import Path
from typing import (
    Any,
    Dict,
    List,
    Optional,
)

from .colors import Colors
from .config import (
    BOARD_DIR,
    get_app_name,
    get_brand_binary_dir,
)


def parse_partition_size(val_str: str) -> int:
    """Parses integer or hex partition offset/size string into integer bytes."""
    val_str = val_str.strip()
    if val_str.lower().startswith("0x"):
        return int(val_str, 16)
    if val_str.lower().endswith("k") or val_str.lower().endswith("kb"):
        return int(val_str.lower().rstrip("kb").strip()) * 1024
    if val_str.lower().endswith("m") or val_str.lower().endswith("mb"):
        return int(val_str.lower().rstrip("mb").strip()) * 1024 * 1024
    return int(val_str)


def load_partitions(board: str = "rev1_0") -> List[Dict[str, Any]]:
    """Parses yaml/board/partitions.csv into structured partition definitions."""
    p_file = BOARD_DIR / "partitions.csv"
    if not p_file.exists():
        return []

    partitions = []
    with open(p_file, "r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = [p.strip() for p in line.split(",")]
            if len(parts) >= 5:
                name = parts[0]
                ptype = parts[1]
                subtype = parts[2]
                offset = parse_partition_size(parts[3])
                size = parse_partition_size(parts[4])
                partitions.append({
                    "name": name,
                    "type": ptype,
                    "subtype": subtype,
                    "offset": offset,
                    "offset_hex": f"0x{offset:06X}",
                    "size_bytes": size,
                    "size_kb": size / 1024.0,
                })
    return partitions


def locate_esp_idf_size_file(brand: str) -> Optional[Path]:
    """Finds esp_idf_size.json for a target brand."""
    cand = get_brand_binary_dir(brand) / "esp_idf_size.json"
    return cand if cand.exists() else None


def analyze_memory(brand: str, board: str = "rev1_0", ota_bin_path: Optional[Path] = None) -> Dict[str, Any]:
    """
    Combines partition layout, OTA binary size, and esp_idf_size.json into a comprehensive
    memory and flash analysis structure.
    """
    partitions = load_partitions(board)
    app_partition = next((p for p in partitions if p["subtype"] in ("ota_0", "factory")), None)
    if not app_partition and partitions:
        app_partition = next((p for p in partitions if p["type"] == "app"), None)

    app_part_size = app_partition["size_bytes"] if app_partition else 1966080  # Default 1920 KB

    app_bin_size = 0
    if ota_bin_path and ota_bin_path.exists():
        app_bin_size = ota_bin_path.stat().st_size
    else:
        # Check standard build locations
        cand = get_brand_binary_dir(brand) / f"{get_app_name(brand)}.bin"
        if cand.exists():
            app_bin_size = cand.stat().st_size

    app_free = max(0, app_part_size - app_bin_size)
    app_pct = (app_bin_size / app_part_size * 100.0) if app_part_size else 0.0

    analysis: Dict[str, Any] = {
        "brand": brand,
        "board": board,
        "app_partition_name": app_partition["name"] if app_partition else "ota_0",
        "app_partition_offset": app_partition["offset_hex"] if app_partition else "0x020000",
        "app_partition_size_bytes": app_part_size,
        "app_binary_size_bytes": app_bin_size,
        "app_free_bytes": app_free,
        "app_used_pct": round(app_pct, 2),
        "app_free_pct": round(100.0 - app_pct, 2),
        "dram": None,
        "iram": None,
        "flash_code": None,
        "flash_data": None,
        "rtc_slow": None,
        "partitions": partitions,
    }

    size_file = locate_esp_idf_size_file(brand)
    if size_file and size_file.exists():
        try:
            with open(size_file, "r", encoding="utf-8") as f:
                raw_size = json.load(f)
            for item in raw_size.get("layout", []):
                name = item.get("name")
                used = item.get("used", 0)
                total = item.get("total", 0)
                free = item.get("free", 0)
                pct = (used / total * 100.0) if total else 0.0

                record = {
                    "used_bytes": used,
                    "total_bytes": total,
                    "free_bytes": free,
                    "used_pct": round(pct, 2),
                }

                if name == "DRAM":
                    analysis["dram"] = record
                elif name == "IRAM":
                    analysis["iram"] = record
                elif name == "Flash Code":
                    analysis["flash_code"] = record
                elif name == "Flash Data":
                    analysis["flash_data"] = record
                elif name == "RTC SLOW":
                    analysis["rtc_slow"] = record
        except Exception:
            pass

    return analysis


def render_progress_bar(pct: float, width: int = 20) -> str:
    """Renders a color-coded ASCII progress bar based on percentage."""
    filled = int(round(width * (pct / 100.0)))
    filled = max(0, min(width, filled))
    empty = width - filled

    if pct >= 90.0:
        color = Colors.RED
    elif pct >= 75.0:
        color = Colors.YELLOW
    else:
        color = Colors.GREEN

    bar = f"{color}[{'=' * filled}{' ' * empty}]{Colors.RESET}"
    return f"{bar} {color}{pct:5.1f}%{Colors.RESET}"


def print_memory_tile(analysis: Dict[str, Any]) -> None:
    """Renders a formatted memory and partition dashboard tile to the terminal."""
    brand = analysis.get("brand", "unknown")
    board = analysis.get("board", "unknown")
    app_part_name = analysis.get("app_partition_name", "ota_0")
    app_part_offset = analysis.get("app_partition_offset", "0x020000")
    app_bin_size = analysis.get("app_binary_size_bytes", 0)
    app_part_size = analysis.get("app_partition_size_bytes", 1)
    app_free = analysis.get("app_free_bytes", 0)
    app_pct = analysis.get("app_used_pct", 0.0)
    app_free_pct = analysis.get("app_free_pct", 100.0)

    print(f"\n{Colors.BOLD}{'=' * 72}{Colors.RESET}")
    print(f"{Colors.BOLD}Linker Memory & Flash Partition Map ({brand} • {board}){Colors.RESET}")
    print(f"{Colors.BOLD}{'=' * 72}{Colors.RESET}")

    # App Partition (Flash OTA)
    app_bar = render_progress_bar(app_pct, 20)
    app_bin_kb = app_bin_size / 1024.0
    app_part_kb = app_part_size / 1024.0
    app_free_kb = app_free / 1024.0

    print(f"  {Colors.BOLD}App Slot ({app_part_name} @ {app_part_offset}){Colors.RESET}: {app_bar}")
    print(f"    ↳ Binary Size : {Colors.CYAN}{app_bin_kb:6.1f} KB{Colors.RESET} ({app_bin_size:,} bytes)")
    print(f"    ↳ Free Space  : {Colors.GREEN}{app_free_kb:6.1f} KB{Colors.RESET} ({app_free:,} bytes • {app_free_pct:.1f}% remaining)")
    print(f"    ↳ Total Slot  : {Colors.BOLD}{app_part_kb:6.1f} KB{Colors.RESET} ({app_part_size:,} bytes)")

    # DRAM (RAM / Heap / Stack)
    dram = analysis.get("dram")
    if dram and dram["total_bytes"]:
        d_bar = render_progress_bar(dram["used_pct"], 20)
        d_used_kb = dram["used_bytes"] / 1024.0
        d_free_kb = dram["free_bytes"] / 1024.0
        d_total_kb = dram["total_bytes"] / 1024.0
        print(f"\n  {Colors.BOLD}DRAM (RAM & Heap){Colors.RESET}           : {d_bar}")
        print(f"    ↳ Used: {Colors.CYAN}{d_used_kb:5.1f} KB{Colors.RESET}  |  Free Remaining: {Colors.GREEN}{d_free_kb:5.1f} KB{Colors.RESET} ({d_total_kb:.1f} KB total)")

    # IRAM (Fast ISR Code)
    iram = analysis.get("iram")
    if iram and iram["total_bytes"]:
        i_bar = render_progress_bar(iram["used_pct"], 20)
        i_used_kb = iram["used_bytes"] / 1024.0
        i_free_kb = iram["free_bytes"] / 1024.0
        i_total_kb = iram["total_bytes"] / 1024.0
        print(f"\n  {Colors.BOLD}IRAM (Fast ISR Code){Colors.RESET}         : {i_bar}")
        print(f"    ↳ Used: {Colors.CYAN}{i_used_kb:5.1f} KB{Colors.RESET}  |  Free Remaining: {Colors.GREEN}{i_free_kb:5.1f} KB{Colors.RESET} ({i_total_kb:.1f} KB total)")

    # Partitions Table
    partitions = analysis.get("partitions", [])
    if partitions:
        total_flash_kb = sum(p["size_kb"] for p in partitions)
        print(f"\n  {Colors.BOLD}Flash Partition Map ({int(total_flash_kb)} KB Total Flash):{Colors.RESET}")
        for p in partitions:
            p_name = p["name"]
            p_offset = p["offset_hex"]
            p_size_kb = int(p["size_kb"])
            
            # Annotate purpose
            note = ""
            if p_name == "nvs":
                note = f"{Colors.GRAY}(WiFi & runtime settings){Colors.RESET}"
            elif p_name == "otadata":
                note = f"{Colors.GRAY}(Active OTA boot slot selector){Colors.RESET}"
            elif p_name == "factory_cal":
                note = f"{Colors.CYAN}(Hardware NVS & Calibration){Colors.RESET}"
            elif p_name == "phy_init":
                note = f"{Colors.GRAY}(RF/WiFi calibration){Colors.RESET}"
            elif p_name == app_part_name:
                note = f"{Colors.GREEN}[ACTIVE APP SLOT]{Colors.RESET} {Colors.GRAY}(Used: {app_bin_kb:.1f} KB | Free: {app_free_kb:.1f} KB){Colors.RESET}"
            elif p_name.startswith("ota_"):
                note = f"{Colors.YELLOW}[STANDBY APP SLOT]{Colors.RESET} {Colors.GRAY}(1920 KB OTA mirror slot){Colors.RESET}"

            print(f"    • {p_offset} - {p_name:<11} ({p_size_kb:>4} KB) {note}")

    print(f"{Colors.BOLD}{'=' * 72}{Colors.RESET}\n")
