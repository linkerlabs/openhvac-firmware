"""
OpenHVAC Toolchain: Memory & Flash Partition Analyzer
Extracts linker memory statistics (RAM, DRAM, IRAM, Flash Code/Data) and partition table
utilization from ESP-IDF build artifacts (esp_idf_size.json, partitions.csv),
provides an automated verification checker, and renders formatted memory map reports.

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

from toolchain.colors import Colors
from toolchain.config import (
    BOARD_DIR,
    DIST_DIR,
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
        # Check standard build and dist locations
        bin_dir = get_brand_binary_dir(brand)
        candidates = [
            bin_dir / "openhvac.bin",
            bin_dir / "firmware.ota.bin",
            bin_dir / f"{get_app_name(brand)}.bin",
        ]
        dist_brand_dir = DIST_DIR / brand
        if dist_brand_dir.exists():
            ota_dist_bins = sorted(
                dist_brand_dir.glob("*.ota.bin"),
                key=lambda p: p.stat().st_mtime,
                reverse=True,
            )
            candidates.extend(ota_dist_bins)

        for cand in candidates:
            if cand.exists():
                app_bin_size = cand.stat().st_size
                break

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


def render_progress_bar(pct: float, width: int = 20, colorize: bool = True) -> str:
    """Renders an ASCII progress bar based on percentage."""
    filled = int(round(width * (pct / 100.0)))
    filled = max(0, min(width, filled))
    empty = width - filled

    if not colorize:
        return f"[{'=' * filled}{' ' * empty}] {pct:5.1f}%"

    if pct >= 90.0:
        color = Colors.RED
    elif pct >= 75.0:
        color = Colors.YELLOW
    else:
        color = Colors.GREEN

    bar = f"{color}[{'=' * filled}{' ' * empty}]{Colors.RESET}"
    return f"{bar} {color}{pct:5.1f}%{Colors.RESET}"


def format_memory_tile(analysis: Dict[str, Any], colorize: bool = True) -> str:
    """
    Renders a formatted memory and partition dashboard tile.
    Can emit ANSI colors for interactive terminals or clean plain-text for artifacts.
    """
    b = Colors.BOLD if colorize else ""
    c = Colors.CYAN if colorize else ""
    g = Colors.GREEN if colorize else ""
    y = Colors.YELLOW if colorize else ""
    r = Colors.RED if colorize else ""
    gr = Colors.GRAY if colorize else ""
    rst = Colors.RESET if colorize else ""

    brand = analysis.get("brand", "unknown")
    board = analysis.get("board", "unknown")
    app_part_name = analysis.get("app_partition_name", "ota_0")
    app_part_offset = analysis.get("app_partition_offset", "0x020000")
    app_bin_size = analysis.get("app_binary_size_bytes", 0)
    app_part_size = analysis.get("app_partition_size_bytes", 1)
    app_free = analysis.get("app_free_bytes", 0)
    app_pct = analysis.get("app_used_pct", 0.0)
    app_free_pct = analysis.get("app_free_pct", 100.0)

    lines: List[str] = []
    sep = "=" * 72
    lines.append(f"{b}{sep}{rst}")
    lines.append(f"{b}Linker Memory & Flash Partition Map ({brand} • {board}){rst}")
    lines.append(f"{b}{sep}{rst}")

    # App Partition (Flash Storage)
    app_bar = render_progress_bar(app_pct, 20, colorize=colorize)
    app_bin_kb = app_bin_size / 1024.0
    app_part_kb = app_part_size / 1024.0
    app_free_kb = app_free / 1024.0

    lines.append(f"  {b}App Slot ({app_part_name} @ {app_part_offset}){rst}: {app_bar}")
    lines.append(f"    ↳ Binary Size : {c}{app_bin_kb:6.1f} KB{rst} ({app_bin_size:,} bytes)")

    flash_code = analysis.get("flash_code")
    if flash_code and flash_code.get("used_bytes"):
        code_kb = flash_code["used_bytes"] / 1024.0
        lines.append(f"    ↳ Flash Code  : {code_kb:6.1f} KB (.text code instructions)")

    flash_data = analysis.get("flash_data")
    if flash_data and flash_data.get("used_bytes"):
        data_kb = flash_data["used_bytes"] / 1024.0
        lines.append(f"    ↳ Flash Data  : {data_kb:6.1f} KB (.rodata constants & string pool)")

    lines.append(f"    ↳ Free Space  : {g}{app_free_kb:6.1f} KB{rst} ({app_free:,} bytes • {app_free_pct:.1f}% remaining)")
    lines.append(f"    ↳ Total Slot  : {b}{app_part_kb:6.1f} KB{rst} ({app_part_size:,} bytes)")

    # DRAM (SRAM / Heap / Stack)
    dram = analysis.get("dram")
    if dram and dram.get("total_bytes"):
        d_bar = render_progress_bar(dram["used_pct"], 20, colorize=colorize)
        d_used_kb = dram["used_bytes"] / 1024.0
        d_free_kb = dram["free_bytes"] / 1024.0
        d_total_kb = dram["total_bytes"] / 1024.0
        lines.append(f"\n  {b}DRAM (RAM & Heap){rst}           : {d_bar}")
        lines.append(f"    ↳ Used: {c}{d_used_kb:5.1f} KB{rst}  |  Free Remaining: {g}{d_free_kb:5.1f} KB{rst} ({d_total_kb:.1f} KB total)")

    # IRAM (Fast ISR Code)
    iram = analysis.get("iram")
    if iram and iram.get("total_bytes"):
        i_bar = render_progress_bar(iram["used_pct"], 20, colorize=colorize)
        i_used_kb = iram["used_bytes"] / 1024.0
        i_free_kb = iram["free_bytes"] / 1024.0
        i_total_kb = iram["total_bytes"] / 1024.0
        lines.append(f"\n  {b}IRAM (Fast ISR Code){rst}         : {i_bar}")
        lines.append(f"    ↳ Used: {c}{i_used_kb:5.1f} KB{rst}  |  Free Remaining: {g}{i_free_kb:5.1f} KB{rst} ({i_total_kb:.1f} KB total)")

    # Partitions Table
    partitions = analysis.get("partitions", [])
    if partitions:
        total_flash_kb = sum(p["size_kb"] for p in partitions)
        lines.append(f"\n  {b}Flash Partition Map ({int(total_flash_kb)} KB Total Flash):{rst}")
        for p in partitions:
            p_name = p["name"]
            p_offset = p["offset_hex"]
            p_size_kb = int(p["size_kb"])

            note = ""
            if p_name == "nvs":
                note = f"{gr}(WiFi, persistent prefs & hvac_cfg){rst}"
            elif p_name == "otadata":
                note = f"{gr}(Active OTA boot slot selector){rst}"
            elif p_name == "factory_data":
                note = f"{c}(Hardware Identity, Trims & Ed25519 Auth){rst}"
            elif p_name == "reserved":
                note = f"{gr}(Claimed Diagnostic & Flight Log Buffer){rst}"
            elif p_name == app_part_name:
                note = f"{g}[ACTIVE APP SLOT]{rst} {gr}(Used: {app_bin_kb:.1f} KB | Free: {app_free_kb:.1f} KB){rst}"
            elif p_name.startswith("ota_"):
                note = f"{y}[STANDBY APP SLOT]{rst} {gr}(1984 KB OTA mirror slot){rst}"

            lines.append(f"    • {p_offset} - {p_name:<11} ({p_size_kb:>4} KB) {note}")

    # Automated Safety & Budget Verification Checker
    lines.append(f"\n  {b}Safety & Verification Checker:{rst}")
    if app_bin_size > app_part_size:
        lines.append(f"    {r}✗ [FAIL] CRITICAL OVERFLOW: App binary ({app_bin_kb:.1f} KB) exceeds '{app_part_name}' capacity ({app_part_kb:.1f} KB)!{rst}")
    elif app_pct >= 90.0:
        lines.append(f"    {y}⚠ [WARN] App partition utilization high: {app_pct:.1f}% ({app_free_kb:.1f} KB remaining){rst}")
    else:
        lines.append(f"    {g}✔ [PASS] App binary fits within '{app_part_name}' partition ({app_free_pct:.1f}% headroom remaining){rst}")

    if dram and dram.get("total_bytes"):
        d_pct = dram["used_pct"]
        if d_pct >= 90.0:
            lines.append(f"    {y}⚠ [WARN] Static DRAM allocation high: {d_pct:.1f}% used{rst}")
        else:
            lines.append(f"    {g}✔ [PASS] Static DRAM allocation within SRAM budget ({100.0 - d_pct:.1f}% headroom){rst}")

    if iram and iram.get("total_bytes"):
        i_pct = iram["used_pct"]
        if i_pct >= 90.0:
            lines.append(f"    {y}⚠ [WARN] Fast ISR IRAM utilization high: {i_pct:.1f}% used{rst}")
        else:
            lines.append(f"    {g}✔ [PASS] IRAM ISR routines within IRAM budget ({100.0 - i_pct:.1f}% headroom){rst}")

    lines.append(f"{b}{sep}{rst}\n")
    return "\n".join(lines)


def print_memory_tile(analysis: Dict[str, Any]) -> None:
    """Renders formatted memory tile with ANSI colors directly to the terminal."""
    print(format_memory_tile(analysis, colorize=True))


def generate_memory_map_file(analysis: Dict[str, Any], output_path: Path) -> Path:
    """
    Writes plain-text linker memory and partition map to specified file.
    Uses the exact standardized memory template without ANSI escape codes.
    """
    output_path.parent.mkdir(parents=True, exist_ok=True)
    report_text = format_memory_tile(analysis, colorize=False)
    output_path.write_text(report_text, encoding="utf-8")
    return output_path
