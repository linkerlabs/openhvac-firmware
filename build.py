#!/usr/bin/env python3
"""
OpenHVAC Firmware Builder (Open-Source Edition)
-----------------------------------------------
Lightweight, zero-dependency CLI tool to compile, validate, and flash OpenHVAC firmware.
Works natively with your host ESPHome installation (pip install esphome) or Docker.
"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
import time
from pathlib import Path

from toolchain.binary_inspector import print_binary_info
from toolchain.boards import (
    get_available_boards,
    get_board_metadata,
    load_board_profile,
    resolve_default_board,
)
from toolchain.brands import (
    get_available_brands,
    get_available_experimental_brands,
    get_brand_driver_info,
)
from toolchain.colors import (
    Colors,
    init_terminal_colors,
    log_error,
    log_info,
    log_success,
    log_warn,
)
from toolchain.composer import compose_target
from toolchain.config import (
    BUILD_DIR,
    DEFAULT_ESPHOME_TAG,
    REPO_ROOT,
    format_duration,
    get_build_timestamp,
    get_git_commit_hash,
    resolve_firmware_version,
)
from toolchain.docker_runner import (
    check_docker_environment,
    run_esphome_in_docker,
)
from toolchain.lock import (
    BuildLock,
    record_last_action,
)


def run_esphome_command(action: str, config_file: Path, tag: str = DEFAULT_ESPHOME_TAG) -> int:
    """
    Executes requested ESPHome action.
    Prioritizes native host ESPHome CLI if installed, otherwise uses Docker container.
    """
    esphome_cli = shutil.which("esphome")
    rel_config = config_file.relative_to(REPO_ROOT).as_posix()

    if esphome_cli:
        log_info(f"Using native host ESPHome ({esphome_cli})...")
        cmd = [esphome_cli, action, rel_config]
        return subprocess.run(cmd, cwd=REPO_ROOT).returncode

    log_info("Host ESPHome CLI not detected. Running inside official ESPHome Docker container...")
    check_docker_environment(tag)
    return run_esphome_in_docker(config_file=config_file, action=action, tag=tag)


def clean_build_artifacts() -> None:
    """Removes temporary .build directory."""
    if BUILD_DIR.exists():
        log_info(f"Cleaning {BUILD_DIR}...")
        shutil.rmtree(BUILD_DIR, ignore_errors=True)
        log_success("Build directory cleaned.")
    else:
        log_info("Build directory is already clean.")


def main() -> int:
    init_terminal_colors()
    default_board = resolve_default_board()

    parser = argparse.ArgumentParser(
        description="OpenHVAC Firmware Builder (Open-Source Edition)",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""
Examples:
  python build.py                           # Build all brands for default board (Rev 1.0)
  python build.py --brand mitsubishi        # Build Mitsubishi for Rev 1.0 hardware
  python build.py --brand daikin --board diy_esp32 # Build Daikin for generic ESP32 DevKit
  python build.py --brand mitsubishi -a config     # Validate YAML syntax only
  python build.py --brand mitsubishi -a run        # Compile and flash to connected ESP32 over USB
  python build.py --list                    # List available brands and boards
  python build.py --clean                   # Clean temporary build files
        """,
    )

    parser.add_argument(
        "-b", "--brand",
        default="all",
        help="Brand to build (e.g. mitsubishi, daikin, midea, panasonic, hisense, or 'all'). Default: all",
    )
    parser.add_argument(
        "--board",
        default=default_board,
        help=f"Target hardware board profile (default: {default_board})",
    )
    parser.add_argument(
        "-a", "--action",
        default="compile",
        choices=["compile", "config", "run", "upload", "logs"],
        help="ESPHome action to perform (default: compile)",
    )
    parser.add_argument(
        "--inspect",
        metavar="BIN_FILE",
        help="Inspect embedded ESP32 binary header (esp_app_desc_t) of a .bin file",
    )
    parser.add_argument(
        "--list",
        action="store_true",
        help="List all discovered brands and board profiles.",
    )
    parser.add_argument(
        "--clean",
        action="store_true",
        help="Remove .build directory and exit.",
    )
    parser.add_argument(
        "--tag",
        default=DEFAULT_ESPHOME_TAG,
        help=f"ESPHome docker tag when using container runner (default: {DEFAULT_ESPHOME_TAG})",
    )

    args = parser.parse_args()

    if args.clean:
        clean_build_artifacts()
        return 0

    if args.inspect:
        target_path = Path(args.inspect)
        if not target_path.exists():
            log_error(f"File not found: {args.inspect}")
            return 1
        print_binary_info(target_path)
        return 0

    available_brands = get_available_brands()
    available_experimental = get_available_experimental_brands()
    available_boards = get_available_boards()

    if args.list:
        print(f"\n{Colors.BOLD}Available HVAC Brands ({len(available_brands)}):{Colors.RESET}")
        for b in available_brands:
            b_info = get_brand_driver_info(b)
            driver = b_info.get("integration", "native")
            print(f"  • {b:<14} [{driver}]")
        if available_experimental:
            print(f"\n{Colors.BOLD}Experimental Brands ({len(available_experimental)}):{Colors.RESET}")
            for b in available_experimental:
                print(f"  • {b}")
        print(f"\n{Colors.BOLD}Available Board Profiles ({len(available_boards)}):{Colors.RESET}")
        for bd in available_boards:
            meta = get_board_metadata(bd)
            name = meta.get("board_name", bd)
            rev = meta.get("board_rev", "1.0")
            print(f"  • {bd:<14} ({name} Rev {rev})")
        print()
        return 0

    # Validate target board profile
    if args.board not in available_boards:
        log_error(f"Board '{args.board}' not found! Available: {', '.join(available_boards)}")
        return 1

    try:
        load_board_profile(args.board)
    except Exception as e:
        log_error(f"Failed to load board profile '{args.board}': {e}")
        return 1

    # Resolve target brands
    all_targets = available_brands + available_experimental
    if args.brand == "all":
        targets = available_brands
    else:
        clean_brand = Path(args.brand).stem.lower()
        if clean_brand not in all_targets:
            log_error(f"Brand '{clean_brand}' not found! Available: {', '.join(available_brands)}")
            return 1
        targets = [clean_brand]

    commit_hash = get_git_commit_hash()
    timestamp = get_build_timestamp()
    meta = get_board_metadata(args.board)

    print(f"\n{Colors.BOLD}{'=' * 60}{Colors.RESET}")
    print(f"{Colors.BOLD}OpenHVAC Firmware Builder{Colors.RESET}")
    if len(targets) == 1:
        print(f"Firmware Version : {Colors.GREEN}v{resolve_firmware_version(targets[0])}{Colors.RESET} (commit: {commit_hash})")
    else:
        print(f"Firmware Version : {Colors.GREEN}Multi-Target Monorepo{Colors.RESET} (commit: {commit_hash})")
    print(f"Hardware Board   : {Colors.CYAN}{args.board}{Colors.RESET} ({meta.get('board_name', args.board)} Rev {meta.get('board_rev', '1.0')})")
    print(f"Action           : {Colors.CYAN}{args.action}{Colors.RESET}")
    print(f"Target Brands    : {Colors.CYAN}{', '.join(targets)}{Colors.RESET}")
    print(f"{Colors.BOLD}{'=' * 60}{Colors.RESET}\n")

    # Acquire build lock for compilation / flashing operations
    lock = None
    if args.action in ("compile", "upload", "run"):
        lock = BuildLock(action=args.action, brand=args.brand, board=args.board)
        if not lock.acquire():
            return 1

    start_time = time.monotonic()
    success = False
    try:
        for target in targets:
            ver = resolve_firmware_version(target)
            log_info(f"Composing configuration for {target.upper()} v{ver} on {args.board}...")
            config_path = compose_target(
                brand=target,
                board=args.board,
                version=ver,
                timestamp=timestamp,
            )
            log_info(f"Executing '{args.action}' on {config_path.name}...")
            ret = run_esphome_command(args.action, config_path, tag=args.tag)
            if ret != 0:
                log_error(f"Action '{args.action}' failed for '{target}' (exit code: {ret})")
                return ret
            log_success(f"Action '{args.action}' completed for '{target}'!")

        success = True
        log_success(f"All {len(targets)} target operations completed successfully in {format_duration(time.monotonic() - start_time)}!")
        return 0
    finally:
        duration = time.monotonic() - start_time
        if lock:
            lock.release()
        record_last_action(
            action=args.action,
            brand=args.brand,
            board=args.board,
            status="SUCCESS" if success else "FAILED",
            duration_sec=duration,
        )


if __name__ == "__main__":
    sys.exit(main())
