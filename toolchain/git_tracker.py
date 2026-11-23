"""Git repository status querying and build tracking header generation."""

import os
import subprocess
from pathlib import Path

# Relative anchor to root repository
REPO_ROOT = Path(__file__).resolve().parent.parent


def get_git_tag(brand: str | None = None) -> str | None:
    """
    Returns git tag for the repository, optionally scoped to a specific brand.
    Checks exact-match tags first, then falls back to most recent tag on branch.
    """
    if brand:
        patterns = [f"{brand}/v*", f"{brand}-v*"]
        # 1. Exact match on HEAD for brand
        for pat in patterns:
            try:
                res = subprocess.run(
                    ["git", "describe", "--tags", "--exact-match", "--match", pat],
                    cwd=REPO_ROOT,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.DEVNULL,
                    text=True,
                    timeout=2,
                )
                if res.returncode == 0 and res.stdout.strip():
                    return res.stdout.strip()
            except Exception:
                pass
        # 2. Nearest tag on current branch for brand
        for pat in patterns:
            try:
                res = subprocess.run(
                    ["git", "describe", "--tags", "--abbrev=0", "--match", pat],
                    cwd=REPO_ROOT,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.DEVNULL,
                    text=True,
                    timeout=2,
                )
                if res.returncode == 0 and res.stdout.strip():
                    return res.stdout.strip()
            except Exception:
                pass

    # 3. Global tag exact match on HEAD (only match fleet-wide tags like v*, not brand-scoped tags)
    try:
        res = subprocess.run(
            ["git", "describe", "--tags", "--exact-match", "--match", "v*"],
            cwd=REPO_ROOT,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            timeout=2,
        )
        if res.returncode == 0 and res.stdout.strip():
            return res.stdout.strip()
    except Exception:
        pass

    return None


def get_all_local_tags(repo_root: Path | None = None) -> list[str]:
    """Returns chronologically sorted list of all Git tags present in the local repository."""
    root = repo_root or REPO_ROOT
    try:
        res = subprocess.run(
            ["git", "tag", "-l", "--sort=creatordate"],
            cwd=root,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            timeout=5,
        )
        if res.returncode == 0:
            tags = [t.strip() for t in res.stdout.splitlines() if t.strip()]
            if tags:
                return tags
    except Exception:
        pass

    try:
        res = subprocess.run(
            ["git", "tag", "-l"],
            cwd=root,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            timeout=5,
        )
        if res.returncode == 0:
            return sorted([t.strip() for t in res.stdout.splitlines() if t.strip()])
    except Exception:
        pass
    return []


def get_git_commit_hash() -> str:
    """Returns short commit hash or 'unknown'."""
    try:
        res = subprocess.run(
            ["git", "rev-parse", "--short", "HEAD"],
            cwd=REPO_ROOT,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            timeout=2,
        )
        if res.returncode == 0 and res.stdout.strip():
            return res.stdout.strip()
    except Exception:
        pass
    return "unknown"


def is_git_dirty() -> bool:
    """
    Returns True if firmware source code has uncommitted modifications.
    Filters out transient build outputs and distribution catalog index (channels.json).
    """
    try:
        res = subprocess.run(
            ["git", "status", "--porcelain"],
            cwd=REPO_ROOT,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            timeout=2,
        )
        if res.returncode != 0:
            return False
        for raw_line in res.stdout.splitlines():
            line = raw_line.strip()
            if not line:
                continue
            parts = line.split(maxsplit=1)
            if len(parts) < 2:
                continue
            fpath = parts[1].replace("\\", "/").strip('"')
            # Ignore fleet distribution catalogs, generated dist/out artifacts, and temporary configs
            if fpath in ("channels.json", "dist", "out") or fpath.startswith(("dist/", ".build/", "out/")):
                continue
            return True
        return False
    except Exception:
        return False


def get_git_branch() -> str:
    """Returns current git branch name or 'main'."""
    try:
        res = subprocess.run(
            ["git", "rev-parse", "--abbrev-ref", "HEAD"],
            cwd=REPO_ROOT,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            timeout=2,
        )
        if res.returncode == 0 and res.stdout.strip():
            return res.stdout.strip()
    except Exception:
        pass
    return "main"


def _parse_pin(val: str | None, default: int) -> int:
    if not val:
        return default
    digits = "".join(c for c in str(val) if c.isdigit())
    return int(digits) if digits else default


def sync_build_info_header(board: str | None = None) -> Path:
    """
    Generates transient components/openhvac_core/build_info.h.
    Extracts hardware pin definitions directly from yaml/board/<board>.yaml.
    Only writes to disk if content has changed to preserve Ninja compiler cache mtime.
    """
    commit = get_git_commit_hash()
    dirty_flag = is_git_dirty()
    dirty_suffix = "-dirty" if dirty_flag else ""
    branch = get_git_branch()

    pin_tx, pin_rx, pin_led, pin_adc, pin_diag_tx, pin_diag_rx = 17, 16, 2, 33, 1, 3
    board_name, board_rev = "openhvac", "1.0"
    board_target = board or "rev1_0"
    try:
        from .boards import load_board_profile
        _, subs, _ = load_board_profile(board_target)
        board_name = subs.get("board_name", "openhvac")
        board_rev = subs.get("board_rev", "1.0")
        pin_tx = _parse_pin(subs.get("hvac_tx_pin"), 17)
        pin_rx = _parse_pin(subs.get("hvac_rx_pin"), 16)
        pin_led = _parse_pin(subs.get("status_led_pin"), 2)
        pin_adc = _parse_pin(subs.get("buck_adc_pin"), 33)
        pin_diag_tx = _parse_pin(subs.get("diag_tx_pin"), 1)
        pin_diag_rx = _parse_pin(subs.get("diag_rx_pin"), 3)
    except Exception:
        pass

    header_path = REPO_ROOT / "components" / "openhvac_core" / "build_info.h"
    official_flag = 1 if os.environ.get("OPENHVAC_OFFICIAL_BUILD", "").lower() in ("1", "true", "yes") else 0
    content = f"""// Auto-generated build tracking header - DO NOT EDIT MANUALLY
#pragma once

#define OPENHVAC_GIT_COMMIT "{commit}{dirty_suffix}"
#define OPENHVAC_GIT_BRANCH "{branch}"
#define OPENHVAC_IS_DIRTY   {1 if dirty_flag else 0}
#define OPENHVAC_OFFICIAL_BUILD {official_flag}

// Hardware Profile Definitions extracted from yaml/board/{board_target}.yaml
#define OPENHVAC_BOARD_NAME     "{board_name}"
#define OPENHVAC_BOARD_REV      "{board_rev}"

// Hardware Pinout Definitions extracted from yaml/board/{board_target}.yaml
#define OPENHVAC_PIN_HVAC_TX    {pin_tx}
#define OPENHVAC_PIN_HVAC_RX    {pin_rx}
#define OPENHVAC_PIN_STATUS_LED {pin_led}
#define OPENHVAC_PIN_BUCK_ADC   {pin_adc}
#define OPENHVAC_PIN_DIAG_TX    {pin_diag_tx}
#define OPENHVAC_PIN_DIAG_RX    {pin_diag_rx}
"""
    if header_path.exists():
        try:
            existing = header_path.read_text(encoding="utf-8")
            if existing == content:
                return header_path
        except Exception:
            pass

    header_path.parent.mkdir(parents=True, exist_ok=True)
    header_path.write_text(content, encoding="utf-8")
    return header_path
