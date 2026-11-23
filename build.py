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
    DIST_DIR,
    OUT_DIR,
    REPO_ROOT,
    format_duration,
    get_app_name,
    get_brand_binary_dir,
    get_build_timestamp,
    resolve_firmware_version,
)
from toolchain.docker_runner import (
    check_docker_environment,
    run_esphome_in_docker,
)
from toolchain.execution import (
    managed_build_lock,
    print_preflight_banner,
    resolve_board_target,
    resolve_brand_targets,
)
from toolchain.memory_analyzer import (
    analyze_memory,
    generate_memory_map_file,
    print_memory_tile,
)


def run_esphome_command(
    action: str,
    config_file: Path,
    tag: str = DEFAULT_ESPHOME_TAG,
    force_docker: bool = False,
) -> int:
    """
    Executes requested ESPHome action.
    Prioritizes native host ESPHome CLI if installed, unless force_docker=True or not found.
    """
    esphome_cli = shutil.which("esphome")
    rel_config = config_file.relative_to(REPO_ROOT).as_posix()

    if not force_docker and esphome_cli:
        log_info(f"Using native host ESPHome ({esphome_cli})...")
        cmd = [esphome_cli, action, rel_config]
        return subprocess.run(cmd, cwd=REPO_ROOT).returncode

    if force_docker:
        log_info(f"Force Docker mode enabled. Running inside official ESPHome Docker container ({tag})...")
    else:
        log_info("Host ESPHome CLI not detected. Running inside official ESPHome Docker container...")
    check_docker_environment(tag)
    return run_esphome_in_docker(config_file=config_file, action=action, tag=tag)


def clean_build_artifacts() -> None:
    """Removes temporary .build and out directories."""
    cleaned = False
    if BUILD_DIR.exists():
        log_info(f"Cleaning {BUILD_DIR}...")
        shutil.rmtree(BUILD_DIR, ignore_errors=True)
        log_success("Build directory cleaned.")
        cleaned = True
    if OUT_DIR.exists():
        log_info(f"Cleaning {OUT_DIR}...")
        shutil.rmtree(OUT_DIR, ignore_errors=True)
        log_success("Output directory cleaned.")
        cleaned = True
    if not cleaned:
        log_info("Build and output directories are already clean.")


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
  python build.py --brand daikin            # Build Daikin for Rev 1.0 hardware
  python build.py --brand mitsubishi -a config     # Validate YAML syntax only
  python build.py --brand mitsubishi -a run        # Compile and flash to connected ESP32 over USB
  python build.py --brand mitsubishi --size # Inspect Flash, SRAM, and partition budget
  python build.py --size                    # Inspect memory layout for all built brands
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
        "--size",
        action="store_true",
        help="Analyze and print linker memory, Flash, and SRAM utilization for target brand(s).",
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
    parser.add_argument(
        "--docker",
        action="store_true",
        help="Force execution inside Docker container even if native ESPHome is installed.",
    )
    parser.add_argument(
        "--test",
        action="store_true",
        help="Run the automated test suite (Python toolchain + Host-Native C++ SIL).",
    )

    args = parser.parse_args()

    # Open-Source edition builds are strictly and automatically community builds
    import os
    os.environ["OPENHVAC_OFFICIAL_BUILD"] = "0"

    if args.test:
        import unittest
        from toolchain.test_runner_cpp import run_cpp_unit_tests

        log_info("Executing Python toolchain unit test suite (tests/)...")
        loader = unittest.TestLoader()
        suite = loader.discover("tests")
        runner = unittest.TextTestRunner(verbosity=2)
        py_result = runner.run(suite)
        if not py_result.wasSuccessful():
            log_error("Python toolchain unit tests failed!")
            return 1

        log_success(f"Python toolchain tests passed ({py_result.testsRun} tests).")

        log_info("Executing Host-Native C++ SIL unit test suite (tests/cpp/)...")
        cpp_code = run_cpp_unit_tests()
        if cpp_code != 0:
            log_error("Host C++ SIL unit tests failed!")
            return cpp_code

        log_success("All Python toolchain and C++ Host SIL unit tests passed successfully!")
        return 0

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

    if args.size:
        board, _, board_err = resolve_board_target(args.board)
        if board_err:
            log_error(board_err)
            return 1

        targets, brand_err = resolve_brand_targets(args.brand)
        if brand_err:
            log_error(brand_err)
            return 1

        for target in targets:
            analysis = analyze_memory(target, board)
            print_memory_tile(analysis)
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

    # Resolve target hardware board profile
    board, meta, board_err = resolve_board_target(args.board)
    if board_err:
        log_error(board_err)
        return 1

    # Resolve target HVAC brands
    targets, brand_err = resolve_brand_targets(args.brand)
    if brand_err:
        log_error(brand_err)
        return 1

    timestamp = get_build_timestamp()
    print_preflight_banner(
        title="OpenHVAC Firmware Builder",
        board=board,
        board_meta=meta,
        action=args.action,
        targets=targets,
        timestamp=timestamp,
    )

    start_time = time.monotonic()
    with managed_build_lock(action=args.action, brand=args.brand, board=board) as tracker:
        for target in targets:
            ver = resolve_firmware_version(target)
            log_info(f"Composing configuration for {target.upper()} v{ver} on {board}...")
            config_path = compose_target(
                brand=target,
                board=board,
                version=ver,
                timestamp=timestamp,
            )
            log_info(f"Executing '{args.action}' on {config_path.name}...")
            ret = run_esphome_command(args.action, config_path, tag=args.tag, force_docker=args.docker)
            if ret != 0:
                log_error(f"Action '{args.action}' failed for '{target}' (exit code: {ret})")
                tracker.set_failed(f"Failed on {target}")
                return ret
            log_success(f"Action '{args.action}' completed for '{target}'!")

            if args.action in ("compile", "run"):
                try:
                    mem_analysis = analyze_memory(target, board)
                    print_memory_tile(mem_analysis)

                    bin_dir = get_brand_binary_dir(target)
                    app_name = get_app_name(target)
                    out_brand_dir = OUT_DIR / target
                    out_brand_dir.mkdir(parents=True, exist_ok=True)

                    if bin_dir.exists():
                        map_file = generate_memory_map_file(mem_analysis, bin_dir / "memory_map.txt")
                        generate_memory_map_file(mem_analysis, out_brand_dir / "memory_map.txt")
                        log_info(f"Memory map checker report generated: {map_file.relative_to(REPO_ROOT)}")

                    dist_brand_dir = DIST_DIR / target
                    if dist_brand_dir.exists():
                        generate_memory_map_file(mem_analysis, dist_brand_dir / "memory_map.txt")

                    # Stage compiled binaries into out/<brand>/
                    factory_candidates = [
                        bin_dir / "firmware.factory.bin",
                        bin_dir / f"{app_name}.factory.bin",
                        bin_dir / "openhvac.factory.bin",
                    ]
                    ota_candidates = [
                        bin_dir / "firmware.ota.bin",
                        bin_dir / f"{app_name}.bin",
                        bin_dir / "openhvac.bin",
                    ]
                    factory_src = max((c for c in factory_candidates if c.exists()), key=lambda p: p.stat().st_mtime, default=None)
                    ota_src = max((c for c in ota_candidates if c.exists()), key=lambda p: p.stat().st_mtime, default=None)

                    # Clean previous binary artifacts in out/<brand>/ to keep it neat
                    for old_bin in out_brand_dir.glob("*.bin"):
                        try:
                            old_bin.unlink()
                        except Exception:
                            pass

                    factory_dest = None
                    ota_dest = None
                    if factory_src and factory_src.exists():
                        factory_dest = out_brand_dir / f"openhvac-{target}-{ver}.factory.bin"
                        shutil.copy2(factory_src, factory_dest)

                    if ota_src and ota_src.exists():
                        ota_dest = out_brand_dir / f"openhvac-{target}-{ver}.ota.bin"
                        shutil.copy2(ota_src, ota_dest)

                    # Flashing instructions for developer / end-user
                    if factory_dest and factory_dest.exists():
                        try:
                            rel_bin = str(factory_dest.relative_to(REPO_ROOT)).replace("\\", "/")
                        except ValueError:
                            rel_bin = str(factory_dest).replace("\\", "/")
                        print()
                        print(f"{Colors.BOLD}{Colors.CYAN}--- Firmware Flashing Guide ---{Colors.RESET}")
                        print(f"  • Factory Binary : {Colors.GREEN}{rel_bin}{Colors.RESET}")
                        if ota_dest and ota_dest.exists():
                            try:
                                rel_ota = str(ota_dest.relative_to(REPO_ROOT)).replace("\\", "/")
                            except ValueError:
                                rel_ota = str(ota_dest).replace("\\", "/")
                            print(f"  • OTA Binary     : {Colors.CYAN}{rel_ota}{Colors.RESET}")
                        print(f"  • Flash via USB  : {Colors.YELLOW}esptool.py --chip esp32 write_flash 0x0 {rel_bin}{Colors.RESET}")
                        print()
                except Exception as e:
                    log_warn(f"Memory analysis checker skipped: {e}")

        tracker.set_success()
        log_success(f"All {len(targets)} target operations completed successfully in {format_duration(time.monotonic() - start_time)}!")
        return 0


if __name__ == "__main__":
    sys.exit(main())
