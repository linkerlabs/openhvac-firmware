"""Shared execution orchestration, target resolution, and preflight gates."""

from __future__ import annotations

import sys
import time
from contextlib import contextmanager
from pathlib import Path
from typing import (
    Generator,
    Sequence,
)

from .boards import (
    get_available_boards,
    get_board_metadata,
    load_board_profile,
    resolve_default_board,
)
from .brands import (
    get_available_brands,
    get_available_experimental_brands,
)
from .colors import (
    Colors,
    log_error,
    log_info,
    log_success,
    log_warn,
)
from .config import (
    format_duration,
    get_build_timestamp,
    get_git_commit_hash,
    is_git_dirty,
    resolve_firmware_version,
)
from .lock import (
    BuildLock,
    record_last_action,
)

__all__ = [
    "managed_build_lock",
    "print_preflight_banner",
    "resolve_board_target",
    "resolve_brand_targets",
]


def resolve_brand_targets(brand_arg: str | None = "all") -> tuple[list[str], str | None]:
    """
    Resolves requested brand target(s) against available production and experimental catalogs.
    Returns (targets, error_message). On error, targets is empty.
    """
    available_brands = get_available_brands()
    available_experimental = get_available_experimental_brands()

    if not brand_arg or brand_arg.lower() == "all":
        return available_brands, None

    clean_brand = Path(brand_arg).stem.lower()
    if clean_brand in available_brands or clean_brand in available_experimental:
        return [clean_brand], None

    err = (
        f"Brand '{clean_brand}' not found in yaml/brands/ or yaml/experimental/!\n"
        f"Available brands: {', '.join(available_brands)}"
    )
    if available_experimental:
        err += f"\nExperimental brands: {', '.join(available_experimental)}"
    return [], err


def resolve_board_target(board_arg: str | None = None) -> tuple[str, dict, str | None]:
    """
    Resolves and validates hardware board profile against yaml/board/ catalog.
    Returns (board, metadata_dict, error_message). On error, error_message is populated.
    """
    available_boards = get_available_boards()
    target_board = board_arg or resolve_default_board()

    if target_board not in available_boards:
        err = (
            f"Board profile '{target_board}' not found in yaml/board/!\n"
            f"Available boards: {', '.join(available_boards)}"
        )
        return target_board, {}, err

    try:
        load_board_profile(target_board)
    except Exception as e:
        return target_board, {}, f"Failed to load board profile '{target_board}': {e}"

    meta = get_board_metadata(target_board)
    return target_board, meta, None


def print_preflight_banner(
    title: str,
    board: str,
    board_meta: dict,
    action: str,
    targets: Sequence[str],
    timestamp: str | None = None,
    commit_hash: str | None = None,
) -> None:
    """Renders a standardized ASCII pre-flight execution gate."""
    ts = timestamp or get_build_timestamp()
    dirty_suffix = "-dirty" if is_git_dirty() else ""
    commit = commit_hash or f"{get_git_commit_hash()}{dirty_suffix}"
    board_name = board_meta.get("board_name", board)
    board_rev = board_meta.get("board_rev", "1.0")

    if len(targets) == 1:
        fw_display = f"v{resolve_firmware_version(targets[0])}"
    else:
        base_ver = resolve_firmware_version()
        fw_display = f"Multi-Target Monorepo (baseline v{base_ver})"

    print(f"\n{Colors.BOLD}{'=' * 65}{Colors.RESET}")
    print(f"{Colors.BOLD}{title}{Colors.RESET}")
    print(f"Firmware Version : {Colors.GREEN}{fw_display}{Colors.RESET} (commit: {commit})")
    print(f"Board Revision   : {Colors.CYAN}{board}{Colors.RESET} ({board_name} Rev {board_rev})")
    print(f"Action           : {Colors.CYAN}{action}{Colors.RESET}")
    print(f"Target Brands    : {Colors.CYAN}{', '.join(targets)}{Colors.RESET}")
    print(f"Build Timestamp  : {Colors.GRAY}{ts} UTC{Colors.RESET}")
    print(f"{Colors.BOLD}{'=' * 65}{Colors.RESET}\n")


class ActionTracker:
    """Mutable tracker passed into managed_build_lock to record final status."""

    def __init__(self):
        self.status: str = "FAILED"
        self.details: str = ""

    def set_success(self, details: str = "") -> None:
        self.status = "SUCCESS"
        self.details = details

    def set_failed(self, details: str = "") -> None:
        self.status = "FAILED"
        self.details = details


@contextmanager
def managed_build_lock(
    action: str,
    brand: str,
    board: str,
) -> Generator[ActionTracker, None, None]:
    """
    Context manager that acquires BuildLock, tracks elapsed execution time,
    and automatically records the resulting status into the persistent tracking card.
    """
    tracker = ActionTracker()
    lock = BuildLock(action=action, brand=brand, board=board)
    if not lock.acquire():
        sys.exit(1)

    start_time = time.monotonic()
    try:
        yield tracker
    finally:
        duration = time.monotonic() - start_time
        lock.release()
        record_last_action(
            action=action,
            brand=brand,
            board=board,
            status=tracker.status,
            duration_sec=duration,
            details=tracker.details,
        )
