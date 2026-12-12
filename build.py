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

from toolchain.artifacts import stage_brand_artifacts
from toolchain.binary_inspector import DescriptorGuardError
from toolchain.build_guards import BuildGuardError
from toolchain.binary_inspector import print_binary_info
from toolchain.boards import (
    get_available_boards,
    get_board_metadata,
    get_partition_offset,
    resolve_default_board,
)
from toolchain.brands import (
    get_available_brands,
    get_available_experimental_brands,
    get_brand_driver_info,
)
from toolchain.colors import (
    ensure_utf8_stdio,
    Colors,
    init_terminal_colors,
    log_error,
    log_info,
    log_success,
    log_warn,
)
from toolchain.composer import compose_target
from toolchain.native_esphome import find_native_esphome
from toolchain.factory_data import FactoryDataError, load_variants, write_sector
from toolchain.recipes import RecipeError
from toolchain.config import (
    BUILD_DIR,
    DEFAULT_ESPHOME_TAG,
    DIY_DIR,
    REPO_ROOT,
    format_duration,
    get_app_name,
    get_brand_binary_dir,
    get_build_timestamp,
    resolve_firmware_version,
)
from toolchain.docker_runner import (
    check_docker_environment,
    clear_ccache,
    get_ccache_stats,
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
    Uses the host ESPHome CLI if it runs and matches the pinned version, else Docker.
    """
    esphome_cli, env, why_not = (None, {}, "") if force_docker else find_native_esphome(tag)
    rel_config = config_file.relative_to(REPO_ROOT).as_posix()

    if esphome_cli:
        log_info(f"Using native host ESPHome ({esphome_cli})...")
        cmd = [esphome_cli, action, rel_config]
        return subprocess.run(cmd, cwd=REPO_ROOT, env=env).returncode

    if force_docker:
        log_info(f"Force Docker mode enabled. Running inside official ESPHome Docker container ({tag})...")
    else:
        log_info(f"Using the official ESPHome Docker container ({tag}): {why_not}.")
    check_docker_environment(tag)
    return run_esphome_in_docker(config_file=config_file, action=action, tag=tag)


def clean_build_artifacts() -> None:
    """Removes temporary .build and diy directories. dist/ holds releases and is not ours to remove."""
    cleaned = False
    if BUILD_DIR.exists():
        log_info(f"Cleaning {BUILD_DIR}...")
        shutil.rmtree(BUILD_DIR, ignore_errors=True)
        log_success("Build directory (.build/) cleaned.")
        cleaned = True
    if DIY_DIR.exists():
        log_info(f"Cleaning {DIY_DIR}...")
        shutil.rmtree(DIY_DIR, ignore_errors=True)
        log_success("Output directory (diy/) cleaned.")
        cleaned = True
    if not cleaned:
        log_info("Build and output directories are already clean.")


def generate_factory_data(variant: str, rev: str | None, flags: list[str]) -> int:
    """Writes a DIY board's factory_data sector. There is no default variant: a wrong one misreads the hardware."""
    variants = load_variants()
    names = ", ".join(variants)
    if bool(variant) == bool(rev) or (variant and flags):
        log_error(f"Give either a variant name ({names}) or --rev with optional --flag, not both.")
        return 1
    if variant:
        if variant not in variants:
            log_error(f"Unknown variant '{variant}' (known: {names})")
            return 1
        label, rev, flags = variant, variants[variant]["pcb_rev"], variants[variant]["flags"]
    else:
        label = f"custom-rev{rev}"
    try:
        path = write_sector(label, rev, flags)
    except FactoryDataError as exc:
        log_error(str(exc))
        return 1

    # diy/ is in the main tree when this runs from a linked worktree
    rel = path.relative_to(REPO_ROOT).as_posix() if path.is_relative_to(REPO_ROOT) else path.as_posix()
    offset = get_partition_offset(resolve_default_board(), "factory_data")
    log_success(f"Wrote {rel} (PCB Rev {rev}, unsigned; flags: {', '.join(flags) or 'none'})")
    print("\nFlash it once, next to the firmware. OTA updates keep it.")
    print(f"  esptool.py --chip esp32 write_flash {offset} {rel}")
    print("Never write it to a LinkerLabs board: it replaces the factory signature.")
    return 0


def main() -> int:
    init_terminal_colors()
    default_board = resolve_default_board()

    parser = argparse.ArgumentParser(
        description="OpenHVAC Firmware Builder (Open-Source Edition)",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""
Examples:
  python build.py                           # Build all production brands for default board (Rev 1.0)
  python build.py --brand mitsubishi        # Build Mitsubishi for Rev 1.0 hardware
  python build.py --brand daikin            # Build Daikin (experimental) for Rev 1.0 hardware
  python build.py --brand mitsubishi -a config     # Validate YAML syntax only
  python build.py --brand mitsubishi -a run        # Compile and flash over serial (dev board USB)
  python build.py --brand mitsubishi --size # Inspect Flash, SRAM, and partition budget
  python build.py --size                    # Inspect memory layout for all built brands
  python build.py --list                    # List available brands and boards
  python build.py --factory-data rev1.0     # DIY board: write its unsigned factory_data sector
  python build.py --clean                   # Clean temporary build files
  python build.py --ide                     # Configure VS Code / clangd for C++ development
  python build.py --ccache                  # Show compiler cache statistics
  python build.py --sniff 192.168.1.50      # Stream live diagnostics and HVAC bus frames from a device
  python build.py --compat MSZ-GL12         # Check whether your AC model is supported
        """,
    )

    parser.add_argument(
        "-b", "--brand",
        default="all",
        help="Brand to build (e.g. mitsubishi, hisense, an experimental one such as daikin, or 'all' = production brands). Default: all",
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

    parser.add_argument(
        "--ide",
        action="store_true",
        help="Configure the host IDE (VS Code / clangd): sync toolchain headers from Docker and generate compile_flags.txt.",
    )
    parser.add_argument(
        "--ccache",
        action="store_true",
        help="Show statistics of the persistent compiler cache (Docker).",
    )
    parser.add_argument(
        "--ccache-clear",
        action="store_true",
        help="Clear the persistent compiler cache and reset its statistics.",
    )
    parser.add_argument(
        "--sniff",
        nargs="?",
        const="auto",
        metavar="IP[:PORT]",
        help="Connect to a device's diagnostic port (default 8888) and stream live logs and HVAC bus frames.",
    )
    parser.add_argument(
        "--no-keepalive",
        action="store_true",
        help="With --sniff: do not send keep-alive heartbeats (the device closes the session after about 10 s).",
    )
    parser.add_argument(
        "--key-env",
        metavar="NAME",
        help="With --sniff: environment variable holding a keyed device's API key (default: OPENHVAC_NOISE_PSK, if set).",
    )
    parser.add_argument(
        "--plain",
        action="store_true",
        help="With --sniff: ignore any key (a device without one).",
    )
    parser.add_argument(
        "--compat",
        metavar="MODEL",
        help="Look up an AC model or series in the compatibility database (e.g. MSZ-GL12).",
    )

    parser.add_argument(
        "--factory-data",
        nargs="?",
        const="",
        metavar="VARIANT",
        help="DIY boards: write the unsigned factory_data sector for a variant of data/hardware_variants.json "
             "(or use --rev and --flag instead of a name).",
    )
    parser.add_argument("--rev", metavar="MAJOR.MINOR", help="With --factory-data and no variant name: the PCB revision.")
    parser.add_argument(
        "--flag",
        action="append",
        default=[],
        metavar="NAME",
        help="With --factory-data --rev: a populated part (see contract/factory_data.json), repeatable.",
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

    if args.factory_data is not None:
        return generate_factory_data(args.factory_data, args.rev, args.flag)

    if args.clean:
        clean_build_artifacts()
        return 0

    if args.ide:
        from toolchain.ide_setup import setup_ide_environment
        return setup_ide_environment(tag=args.tag)

    if args.ccache_clear:
        check_docker_environment(args.tag)
        log_info("Clearing persistent ccache compiler cache...")
        if clear_ccache(args.tag):
            log_success("ccache cache cleared and statistics zeroed.")
            return 0
        log_error("Failed to clear ccache.")
        return 1

    if args.ccache:
        check_docker_environment(args.tag)
        print(f"\n{Colors.BOLD}Compiler Cache (ccache) Statistics:{Colors.RESET}")
        print(get_ccache_stats(args.tag))
        print()
        return 0

    if args.sniff:
        from toolchain.sniffer import run_bus_sniffer
        return run_bus_sniffer(target=args.sniff, keep_alive=not args.no_keepalive,
                               key_env=args.key_env, plain=args.plain)

    if args.compat:
        from toolchain.compatibility import search_compatibility
        return search_compatibility(args.compat)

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
            try:
                config_path = compose_target(
                    brand=target,
                    board=board,
                    version=ver,
                    timestamp=timestamp,
                )
            except RecipeError as exc:
                log_error(f"Invalid HVAC recipe data: {exc}")
                return 1
            except BuildGuardError as exc:
                log_error(f"Build guard failed while composing '{target}': {exc}")
                tracker.set_failed(f"Build guard failed on {target}")
                return 1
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
                    if bin_dir.exists():
                        map_file = generate_memory_map_file(mem_analysis, bin_dir / "memory_map.txt")
                        log_info(f"Memory map checker report generated: {map_file.relative_to(REPO_ROOT)}")

                    # Stage compiled binaries into diy/<brand>/ using the shared toolchain logic
                    staged = stage_brand_artifacts(target, board, ver, output_dir=DIY_DIR)
                    generate_memory_map_file(mem_analysis, staged.brand_dist / "memory_map.txt")

                    # Flashing instructions for developer / end-user
                    try:
                        rel_factory = str(staged.factory_bin.relative_to(REPO_ROOT)).replace("\\", "/")
                        rel_ota = str(staged.ota_bin.relative_to(REPO_ROOT)).replace("\\", "/")
                    except ValueError:
                        rel_factory = str(staged.factory_bin).replace("\\", "/")
                        rel_ota = str(staged.ota_bin).replace("\\", "/")

                    print()
                    print(f"{Colors.BOLD}{Colors.CYAN}--- Firmware Flashing Guide ---{Colors.RESET}")
                    print(f"  • Factory Binary : {Colors.GREEN}{rel_factory}{Colors.RESET}")
                    print(f"  • OTA Binary     : {Colors.CYAN}{rel_ota}{Colors.RESET}")
                    print(f"  • Flash over UART: {Colors.YELLOW}esptool.py --chip esp32 write_flash 0x0 {rel_factory}{Colors.RESET}")
                    print("    (OpenHVAC board: no USB port, solder to the test pads: docs/guides/flashing.md)")
                    print()
                except DescriptorGuardError as e:
                    log_error(f"Descriptor guard failed for '{target}': {e}")
                    tracker.set_failed(f"Descriptor guard failed on {target}")
                    return 1
                except BuildGuardError as e:
                    log_error(f"Build guard failed for '{target}': {e}")
                    tracker.set_failed(f"Build guard failed on {target}")
                    return 1
                except Exception as e:
                    log_warn(f"Artifact staging or memory analysis skipped: {e}")

        tracker.set_success()
        log_success(f"All {len(targets)} target operations completed successfully in {format_duration(time.monotonic() - start_time)}!")
        return 0


if __name__ == "__main__":
    ensure_utf8_stdio()
    sys.exit(main())
