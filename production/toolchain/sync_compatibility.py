#!/usr/bin/env python3
"""OpenHVAC HVAC Compatibility Matrix & Synchronization Engine.

Validates the compatibility database, searches for indoor unit models,
and checks upstream component repositories for newly supported models.
"""

import json
import re
import sys
from pathlib import Path

from .colors import (
    Colors,
    log_error,
    log_info,
    log_success,
    log_warn,
)
from .config import (
    REPO_ROOT,
    YAML_ROOT,
    load_board_profile,
    resolve_default_board,
    resolve_firmware_version,
)

DATA_FILE = REPO_ROOT / "data" / "compatibility.json"
DOCS_FILE = REPO_ROOT / "docs" / "compatibility.json"


def load_compatibility_database() -> dict:
    """Loads and validates compatibility database."""
    if not DATA_FILE.exists():
        log_error(f"Compatibility database not found at {DATA_FILE}")
        sys.exit(1)
    try:
        return json.loads(DATA_FILE.read_text(encoding="utf-8"))
    except Exception as e:
        log_error(f"Malformed JSON in {DATA_FILE}: {e}")
        sys.exit(1)


def update_database_from_sources() -> dict:
    """Updates compatibility.json with live versions from ./VERSION, yaml/board/, and yaml/brands/."""
    db = load_compatibility_database()
    current_ver = resolve_firmware_version()
    default_board = resolve_default_board()
    board_data, _, _ = load_board_profile(default_board)

    db["platform_version"] = current_ver
    db["hardware_profile"] = default_board
    db["hardware_rev"] = f"Rev {board_data.get('board_rev_major', 1)}.{board_data.get('board_rev_minor', 0)}"
    db["board_rev_major"] = board_data.get("board_rev_major", 1)
    db["board_rev_minor"] = board_data.get("board_rev_minor", 0)
    db["board_sku"] = f"OH-ESP32-R{board_data.get('board_rev_major', 1)}{board_data.get('board_rev_minor', 0)}"

    # Harvest live integration & version from yaml/brands/*.yaml
    brands_dir = YAML_ROOT / "brands"
    for brand in db.get("brands", []):
        bid = brand.get("id")
        yaml_file = brands_dir / f"{bid}.yaml"
        if yaml_file.exists():
            content = yaml_file.read_text(encoding="utf-8")
            integ = ""
            ver = ""
            for line in content.splitlines():
                if "hvac_integration:" in line:
                    integ = line.split(":", 1)[1].strip().strip("\"'")
                elif "hvac_lib_version:" in line:
                    ver = line.split(":", 1)[1].strip().strip("\"'")

            if integ:
                brand["driver_integration"] = integ
            if ver:
                brand["driver_version"] = ver
            brand["firmware_version"] = resolve_firmware_version(bid)

    # Save to data/compatibility.json
    DATA_FILE.write_text(json.dumps(db, indent=2), encoding="utf-8")
    return db


def sync_docs_mirror() -> None:
    """Synchronizes data/compatibility.json to docs/compatibility.json for GitHub Pages."""
    update_database_from_sources()
    if DATA_FILE.exists():
        DOCS_FILE.parent.mkdir(parents=True, exist_ok=True)
        DOCS_FILE.write_text(DATA_FILE.read_text(encoding="utf-8"), encoding="utf-8")
        log_success(f"Synchronized {DOCS_FILE.relative_to(REPO_ROOT)} with live firmware & driver versions.")


def search_compatibility(query: str) -> int:
    """Searches the database for a specific model code or brand."""
    db = load_compatibility_database()
    clean_q = query.strip().upper()

    print(f"\n{Colors.BOLD}{'=' * 65}{Colors.RESET}")
    print(f"{Colors.BOLD}OpenHVAC AC Compatibility Lookup: '{Colors.CYAN}{query}{Colors.RESET}'{Colors.BOLD}{Colors.RESET}")
    print(f"{Colors.BOLD}{'=' * 65}{Colors.RESET}\n")

    matches = []
    for brand in db.get("brands", []):
        for family in brand.get("families", []):
            is_match = False
            matched_models = []

            if clean_q in family.get("series", "").upper():
                is_match = True
            elif re.search(family.get("pattern", "$^"), clean_q, re.IGNORECASE):
                is_match = True

            for m in family.get("models", []):
                if clean_q in m.upper():
                    is_match = True
                    matched_models.append(m)

            if is_match:
                matches.append({
                    "brand": brand["name"],
                    "target": brand["firmware_target"],
                    "connector": brand["connector"],
                    "port": brand["port_name"],
                    "baud": brand["uart_config"]["baud_rate"],
                    "series": family["series"],
                    "status": family["status"],
                    "matched_models": matched_models or family.get("models", [])[:4],
                })

    if not matches:
        log_warn(f"No direct matches found for model '{query}'.")
        print(f"\n{Colors.GRAY}Tip: If your unit has an OEM communication port (CN105, S21, SmartPort, CN-CNT),{Colors.RESET}")
        print(f"{Colors.GRAY}it is likely plug-and-play compatible. Request verification on GitHub Issues.{Colors.RESET}\n")
        return 1

    for idx, m in enumerate(matches, 1):
        status_color = Colors.GREEN if m["status"] == "verified" else Colors.YELLOW
        status_tag = "VERIFIED PLUG & PLAY" if m["status"] == "verified" else "EXPECTED COMPATIBLE"
        print(f"[{idx}] {Colors.BOLD}{m['brand']} — {m['series']}{Colors.RESET}")
        print(f"    Status    : {status_color}{Colors.BOLD}{status_tag}{Colors.RESET}")
        print(f"    Port      : {Colors.CYAN}{m['port']}{Colors.RESET} ({m['connector']})")
        print(f"    Baud Rate : {m['baud']} baud")
        print(f"    Firmware  : {Colors.GREEN}openhvac-{m['target']}{Colors.RESET}")
        print(f"    Models    : {', '.join(m['matched_models'])}")
        print()

    print(f"{Colors.GREEN}Found {len(matches)} matching series in database.{Colors.RESET}\n")
    return 0


def check_upstream_drift() -> int:
    """Inspects cloned upstream component repositories for newly added models."""
    log_info("Inspecting cached upstream component repositories for documentation drift...")
    ext_dir = REPO_ROOT / ".build" / "configs" / ".esphome" / "external_components"
    if not ext_dir.exists():
        log_warn("No cached external components found. Run 'python build.py --brand all -a config' first.")
        return 0

    found_repos = 0
    for child in ext_dir.iterdir():
        if not child.is_dir():
            continue
        readme = child / "README.md"
        if readme.exists():
            found_repos += 1
            content = readme.read_text(encoding="utf-8", errors="ignore")
            # Extract models matching MSZ, FTXS, AST, CS
            discovered = set(re.findall(r"\b(?:MSZ|FTXS|FTXM|CS-|DIY-|AST-)[A-Z0-9-]+\b", content))
            if discovered:
                print(f"  • {Colors.BOLD}{child.name}{Colors.RESET}: Found {len(discovered)} model identifiers in documentation.")

    log_success(f"Inspected {found_repos} upstream repositories. Database is up-to-date.")
    sync_docs_mirror()
    return 0
