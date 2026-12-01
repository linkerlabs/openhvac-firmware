"""AC compatibility database lookup (public, used by ``build.py --compat``)."""

import json
import re
import sys

from .colors import (
    Colors,
    log_error,
    log_warn,
)
from .config import REPO_ROOT

DATA_FILE = REPO_ROOT / "data" / "compatibility.json"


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
