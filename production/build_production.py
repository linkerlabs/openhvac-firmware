#!/usr/bin/env python3
"""
OpenHVAC Firmware Build Orchestrator
------------------------------------
Zero-dependency, cross-platform CLI tool to compile, validate, and package
OpenHVAC firmware directly from brands/ using official ESPHome Docker containers.
"""
import os
import argparse
import shutil
import sys
import time
from pathlib import Path

# Ensure production directory is in Python path for toolchain imports
_PROD_ROOT = Path(__file__).resolve().parent
if str(_PROD_ROOT) not in sys.path:
    sys.path.insert(0, str(_PROD_ROOT))

# Toolchain modules
from toolchain.colors import (
    Colors,
    init_terminal_colors,
    log_error,
    log_info,
    log_success,
    log_warn,
)
from toolchain.config import (
    BUILD_DIR,
    DEFAULT_ESPHOME_TAG,
    DIST_DIR,
    REPO_ROOT,
    YAML_ROOT,
    format_duration,
    get_available_boards,
    get_available_brands,
    get_available_experimental_brands,
    get_board_metadata,
    get_brand_driver_info,
    get_build_timestamp,
    get_git_commit_hash,
    is_git_dirty,
    resolve_default_board,
    resolve_firmware_version,
)
from toolchain.composer import compose_target
from toolchain.docker_runner import (
    check_docker_environment,
    clear_ccache,
    get_ccache_stats,
    run_esphome_in_docker,
)
from toolchain.artifacts import (
    collect_brand_artifacts,
    write_global_release_manifest,
)
from toolchain.binary_inspector import print_binary_info
from toolchain.lock import (
    BuildLock,
    record_last_action,
)
from toolchain.nvs_generator import generate_nvs_binary


def safe_rmtree(path: Path):
    """Recursively removes a directory, clearing read-only attributes on Windows."""
    import stat

    def on_error(func, target_path, exc_info):
        try:
            os.chmod(target_path, stat.S_IWRITE)
            func(target_path)
        except Exception:
            pass

    if path.exists():
        if sys.version_info >= (3, 12):
            shutil.rmtree(path, onexc=on_error)
        else:
            shutil.rmtree(path, onerror=on_error)


def main() -> int:
    init_terminal_colors()

    parser = argparse.ArgumentParser(
        description="OpenHVAC Firmware Build Orchestrator (Docker)",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""
Examples:
  python build.py                           # Build default brand (or prompt/all)
  python build.py --brand mitsubishi        # Build specific brand for Rev 1.0
  python build.py --brand all               # Build all brands found in yaml/brands/
  python build.py --brand mitsubishi -a config # Validate YAML without compiling
  python build.py --list                    # List discovered boards and brands
  python build.py --inspect dist/mitsubishi/openhvac-*.factory.bin
  python build.py --sniff 192.168.3.214     # Stream live diagnostics & bus sniffer
  python build.py --ccache                  # View shared compiler cache statistics
  python build.py --clean                   # Clean build artifacts
        """
    )

    parser.add_argument(
        "-b", "--brand",
        default="all",
        help="Brand to build (e.g., mitsubishi, daikin, midea, panasonic, or 'all'). Default: all",
    )
    parser.add_argument(
        "--board",
        default=None,
        help="Board revision to target (default: auto-discovered from yaml/board/)",
    )
    parser.add_argument(
        "-a", "--action",
        choices=["compile", "config", "clean"],
        default="compile",
        help="ESPHome action to execute (default: compile)",
    )
    parser.add_argument(
        "-l", "--list",
        action="store_true",
        help="List available hardware boards and HVAC brands, then exit",
    )
    parser.add_argument(
        "--inspect",
        metavar="BIN_FILE",
        help="Inspect embedded ESP32 binary header (esp_app_desc_t) of a .bin file",
    )
    parser.add_argument(
        "--ccache",
        action="store_true",
        help="Display persistent ccache compiler cache hit/miss statistics",
    )
    parser.add_argument(
        "--ccache-clear",
        action="store_true",
        help="Clear persistent ccache storage and reset statistics",
    )
    parser.add_argument(
        "--clean",
        action="store_true",
        help="Clean the dist/ and .build/ directories",
    )
    parser.add_argument(
        "--release",
        metavar="BUMP",
        help="Automated release workflow: bump version ('alpha', 'beta', 'rc', 'patch', 'minor', 'major', or explicit 'X.Y.Z[-prerelease]'), build, verify, and tag",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Simulate release workflow (compile, verify, and revert) without creating git commits or tags",
    )
    parser.add_argument(
        "--allow-dirty",
        action="store_true",
        help="Allow running release workflow even if git working directory has unstaged/uncommitted changes",
    )
    parser.add_argument(
        "--sync-ha",
        action="store_true",
        help="Sync compiled .ota.bin binaries and release_manifest.json to adjacent ha-openhvac integration",
    )
    parser.add_argument(
        "-i", "--menu",
        action="store_true",
        help="Launch interactive TUI console for factory jigs & release operations",
    )
    parser.add_argument(
        "-y", "--yes",
        action="store_true",
        help="Skip interactive pre-flight confirmation prompt and proceed immediately",
    )
    parser.add_argument(
        "--nvs",
        action="store_true",
        help="Generate the isolated factory NVS partition binary from yaml/board/<board>_nvs.yaml",
    )
    parser.add_argument(
        "--ide",
        action="store_true",
        help="Configure host IDE (clangd/VS Code): sync toolchain headers from Docker and generate compile_flags.txt",
    )
    parser.add_argument(
        "--size",
        nargs="?",
        const="all",
        metavar="BRAND",
        help="Inspect linker memory statistics and flash partition map (e.g. '--size' or '--size daikin')",
    )
    parser.add_argument(
        "--sniff",
        nargs="?",
        const="auto",
        metavar="IP[:PORT]",
        help="Connect to live OpenHVAC Diagnostic Link & HVAC bus sniffer (e.g. '--sniff 192.168.3.214')",
    )
    parser.add_argument(
        "--no-keepalive",
        action="store_true",
        help="Disable automatic keep-alive heartbeats in sniffer mode (allows 10s watchdog to auto-close)",
    )
    parser.add_argument(
        "--compat",
        nargs="?",
        const="sync",
        metavar="MODEL_OR_SYNC",
        help="Search AC compatibility database or sync with upstream (e.g. '--compat MSZ-GL12' or '--compat sync')",
    )
    parser.add_argument(
        "--verify",
        metavar="PAYLOAD_OR_TOKEN",
        help="Validate OpenHVAC hardware silicon eFuse payload or cold boot token",
    )
    parser.add_argument(
        "--test",
        action="store_true",
        help="Run the automated toolchain unit test suite (tests/)",
    )
    parser.add_argument(
        "-v", "--version",
        action="store_true",
        help="Display firmware release version matrix across all brands or for the specified --brand",
    )
    parser.add_argument(
        "--manifest",
        action="store_true",
        help="Inspect dist/release_manifest.json and display active brand OTA binary packaging status",
    )
    parser.add_argument(
        "--push",
        action="store_true",
        default=None,
        help="Automatically push release commit and tag to git remote origin (in --release mode)",
    )
    parser.add_argument(
        "--no-push",
        action="store_true",
        help="Skip pushing release commit and tag to git remote origin (in --release mode)",
    )
    parser.add_argument(
        "--publish",
        action="store_true",
        default=None,
        help="Automatically publish release assets to GitHub Releases (in --release mode)",
    )
    parser.add_argument(
        "--no-publish",
        action="store_true",
        help="Skip publishing release assets to GitHub Releases (in --release mode)",
    )
    parser.add_argument(
        "--tag",
        default=DEFAULT_ESPHOME_TAG,
        help=f"ESPHome docker tag (default: {DEFAULT_ESPHOME_TAG})",
    )

    args = parser.parse_args()

    # 0. Interactive Console / Menu Mode
    if args.menu:
        from menu import main as menu_main
        menu_main()
        return 0

    # 0b. Sync OTA Artifacts to Home Assistant
    if args.sync_ha:
        from toolchain.sync_ha import sync_artifacts_to_ha
        return 0 if sync_artifacts_to_ha() else 1

    # 1. Automated Release Mode
    if args.release:
        from toolchain.release import execute_release
        push_opt = False if args.no_push else (True if args.push else None)
        publish_opt = False if args.no_publish else (True if args.publish else None)
        return execute_release(
            bump_type=args.release,
            target_brand=args.brand,
            dry_run=args.dry_run,
            allow_dirty=args.allow_dirty,
            target_board=args.board,
            tag=args.tag,
            yes=args.yes,
            push=push_opt,
            publish=publish_opt,
        )

    # 2. Firmware Version Query CLI mode
    if args.version:
        if args.brand and args.brand.lower() != "all":
            b_name = Path(args.brand).stem.lower()
            ver = resolve_firmware_version(b_name)
            print(f"OpenHVAC {b_name} firmware version: v{ver}")
        else:
            base_ver = resolve_firmware_version()
            print(f"\n{Colors.BOLD}OpenHVAC Firmware Release Matrix:{Colors.RESET}")
            print(f"  Fleet Baseline : {Colors.CYAN}v{base_ver}{Colors.RESET} (./VERSION)")
            print(f"  Git Commit     : {Colors.GRAY}{get_git_commit_hash()}{Colors.RESET}")
            print(f"\n{Colors.BOLD}Brand Firmware Targets:{Colors.RESET}")
            for b in get_available_brands():
                b_ver = resolve_firmware_version(b)
                print(f"  • {Colors.GREEN}{b:<14}{Colors.RESET} : {Colors.CYAN}v{b_ver:<8}{Colors.RESET} (yaml/brands/{b}.yaml)")
            if get_available_experimental_brands():
                print(f"\n{Colors.BOLD}Experimental Brands:{Colors.RESET}")
                for b in get_available_experimental_brands():
                    b_ver = resolve_firmware_version(b)
                    print(f"  • {Colors.YELLOW}{b:<14}{Colors.RESET} : {Colors.CYAN}v{b_ver:<8}{Colors.RESET} (yaml/experimental/{b}.yaml)")
            print()
        return 0

    # 3. Release Manifest Summary CLI mode
    if args.manifest:
        from toolchain.artifacts import print_release_manifest_summary
        return print_release_manifest_summary()

    # 4. Binary Inspector CLI mode (with glob pattern expansion)
    if args.inspect:
        inspect_arg = args.inspect
        if any(c in inspect_arg for c in ("*", "?", "[")):
            matched = sorted(Path(".").glob(inspect_arg))
            if not matched:
                log_error(f"No binary files matched pattern: {inspect_arg}")
                return 1
            for mp in matched:
                print_binary_info(mp)
            return 0
        target_path = Path(inspect_arg)
        if not target_path.exists():
            log_error(f"File not found: {inspect_arg}")
            return 1
        print_binary_info(target_path)
        return 0

    # 3. Live Diagnostic & HVAC Bus Sniffer CLI mode
    if args.sniff:
        from toolchain.sniffer import run_bus_sniffer
        return run_bus_sniffer(target=args.sniff, keep_alive=not args.no_keepalive)

    # 4. Compatibility Matrix & Upstream Sync CLI mode
    if args.compat:
        from toolchain.sync_compatibility import (
            check_upstream_drift,
            search_compatibility,
        )
        if args.compat.lower() in ("sync", "check"):
            return check_upstream_drift()
        return search_compatibility(args.compat)

    # 5. Silicon & Hardware Identity Validator CLI mode
    if args.verify:
        from toolchain.nvs_generator import verify_hardware_identity
        return verify_hardware_identity(args.verify)

    # 6. Automated Unit Test Suite
    if args.test:
        import unittest
        loader = unittest.TestLoader()
        suite = loader.discover("tests")
        runner = unittest.TextTestRunner(verbosity=2)
        result = runner.run(suite)
        return 0 if result.wasSuccessful() else 1

    # 3. IDE Setup CLI mode
    if args.ide:
        from toolchain.ide_setup import setup_ide_environment
        return setup_ide_environment(tag=args.tag)

    # 2. ccache Statistics & Management CLI mode
    if args.ccache_clear:
        check_docker_environment(args.tag)
        log_info("Clearing persistent ccache compiler cache...")
        if clear_ccache(args.tag):
            log_success("ccache cache cleared and statistics zeroed.")
        else:
            log_error("Failed to clear ccache.")
        return 0

    if args.ccache:
        check_docker_environment(args.tag)
        print(f"\n{Colors.BOLD}Compiler Cache (ccache) Statistics:{Colors.RESET}")
        stats = get_ccache_stats(args.tag)
        print(stats)
        print()
        return 0

    # 3. Clean CLI mode
    if args.clean or args.action == "clean":
        log_info("Cleaning build artifacts...")
        if DIST_DIR.exists():
            safe_rmtree(DIST_DIR)
            log_success("Removed dist/")
        if BUILD_DIR.exists():
            safe_rmtree(BUILD_DIR)
            log_success("Removed .build/")
        # Also clean legacy build artifacts in .esphome/build if present (preserves toolchain header cache)
        legacy_build = REPO_ROOT / ".esphome" / "build"
        if legacy_build.exists():
            safe_rmtree(legacy_build)
            log_success(f"Removed {legacy_build.relative_to(REPO_ROOT)}")
        log_success("Clean complete.")
        return 0

    # 4. Dedicated NVS generation mode
    if args.nvs:
        target_board = args.board or resolve_default_board()
        check_docker_environment(args.tag)
        try:
            generate_nvs_binary(target_board, tag=args.tag)
            return 0
        except Exception as e:
            log_error(f"Failed to generate factory NVS binary: {e}")
            return 1

    # 3. List CLI mode
    available_boards = get_available_boards()
    available_brands = get_available_brands()
    available_experimental = get_available_experimental_brands()

    # 3. Size / Memory Analyzer CLI mode
    if args.size:
        from toolchain.memory_analyzer import (
            analyze_memory,
            print_memory_tile,
        )
        target_board = args.board or resolve_default_board()
        if args.size == "all":
            if args.brand and args.brand.lower() != "all":
                brands_to_inspect = [Path(args.brand).stem.lower()]
            else:
                brands_to_inspect = available_brands
        else:
            brands_to_inspect = [Path(args.size).stem.lower()]
        for b in brands_to_inspect:
            analysis = analyze_memory(b, target_board)
            print_memory_tile(analysis)
        return 0

    if args.list:
        print(f"\n{Colors.BOLD}Hardware Board Profiles (in yaml/board/):{Colors.RESET}")
        for b in available_boards:
            print(f"  - {Colors.GREEN}{b:<12}{Colors.RESET} (yaml/board/{b}.yaml)")

        print(f"\n{Colors.BOLD}Brand HVAC Integrations (Production - in yaml/brands/):{Colors.RESET}")
        for br in available_brands:
            dinfo = get_brand_driver_info(br)
            bver = resolve_firmware_version(br)
            print(f"  - {Colors.GREEN}{br:<14}{Colors.RESET} [v{bver:<5}] [{Colors.CYAN}{dinfo['ref']:<10}{Colors.RESET}] {Colors.GRAY}{dinfo['source']}{Colors.RESET}")

        if available_experimental:
            print(f"\n{Colors.BOLD}Experimental / Lab Integrations (in yaml/experimental/):{Colors.RESET}")
            for br in available_experimental:
                dinfo = get_brand_driver_info(br)
                bver = resolve_firmware_version(br)
                print(f"  - {Colors.YELLOW}{br:<14}{Colors.RESET} [v{bver:<5}] [{Colors.CYAN}{dinfo['ref']:<10}{Colors.RESET}] {Colors.GRAY}{dinfo['source']}{Colors.RESET}")
        print()
        return 0

    # 4. Resolve Configuration Single Sources of Truth
    firmware_version = resolve_firmware_version()
    board = args.board or resolve_default_board()
    timestamp = get_build_timestamp()
    dirty_suffix = "-dirty" if is_git_dirty() else ""
    commit_hash = f"{get_git_commit_hash()}{dirty_suffix}"

    if board not in available_boards:
        log_error(f"Board profile '{board}' not found in yaml/board/!")
        print(f"Available boards: {', '.join(available_boards)}")
        return 1

    # 5. Resolve Brands to Build
    if args.brand.lower() == "all":
        brands_to_build = available_brands
    else:
        clean_brand = Path(args.brand).stem
        if clean_brand in available_brands:
            brands_to_build = [clean_brand]
        elif clean_brand in available_experimental:
            brands_to_build = [clean_brand]
        else:
            log_error(f"Brand '{clean_brand}' not found in yaml/brands/ or yaml/experimental/!")
            print(f"Available brands: {', '.join(available_brands)}")
            if available_experimental:
                print(f"Experimental brands: {', '.join(available_experimental)}")
            return 1

    # 6. Pre-flight Toolchain Prerequisites Check
    check_docker_environment(args.tag)

    board_meta = get_board_metadata(board)
    board_name = board_meta.get("board_name", board)
    board_rev = board_meta.get("board_rev", "1.0")
    if len(brands_to_build) == 1:
        fw_display = f"v{resolve_firmware_version(brands_to_build[0])}"
    else:
        fw_display = f"Independent Brand Targets (baseline v{firmware_version})"

    print(f"\n{Colors.BOLD}{'=' * 65}{Colors.RESET}")
    print(f"{Colors.BOLD}OpenHVAC Firmware Pre-Flight Gate{Colors.RESET}")
    print(f"Firmware Version : {Colors.GREEN}{fw_display}{Colors.RESET} (commit: {commit_hash})")
    print(f"Board Revision   : {Colors.GREEN}{board}{Colors.RESET} ({board_name} Rev {board_rev})")
    print(f"Action           : {Colors.GREEN}{args.action}{Colors.RESET}")
    print(f"Target Brands    : {Colors.CYAN}{', '.join(brands_to_build)}{Colors.RESET}")
    print(f"Build Timestamp  : {Colors.GRAY}{timestamp} UTC{Colors.RESET}")
    print(f"{Colors.BOLD}{'=' * 65}{Colors.RESET}")

    if args.action == "compile" and not args.yes:
        if sys.stdin.isatty():
            try:
                confirm = input(f"Proceed with build? [{Colors.BOLD}Y/n{Colors.RESET}]: ").strip().lower()
                if confirm not in ("", "y", "yes"):
                    log_warn("Build cancelled by user.")
                    return 0
            except (KeyboardInterrupt, EOFError):
                print()
                log_warn("Build aborted.")
                return 1
        else:
            log_info("Non-interactive terminal detected, auto-accepting pre-flight gate.")
    print()

    brand_manifests = []
    failed_brands = []
    pipeline_start = time.monotonic()

    # Acquire build lock for compilation to prevent concurrent build conflicts
    lock = None
    if args.action == "compile":
        lock = BuildLock(action=args.action, brand=args.brand, board=board)
        if not lock.acquire():
            return 1

    try:
        for brand in brands_to_build:
            brand_start = time.monotonic()
            brand_ver = resolve_firmware_version(brand)
            log_info(f"Composing configuration for {brand.upper()} on {board} (v{brand_ver})...")
            try:
                config_file = compose_target(brand, board, brand_ver, timestamp)
            except Exception as e:
                log_error(f"Failed to compose config for {brand}: {e}")
                failed_brands.append(brand)
                continue

            log_info(f"Running '{args.action}' on {brand} via ESPHome Docker ({args.tag})...")
            code = run_esphome_in_docker(config_file, args.action, args.tag)
            brand_duration = time.monotonic() - brand_start

            if code != 0:
                log_error(f"Build failed for brand '{brand}' with exit code {code} after {format_duration(brand_duration)}")
                failed_brands.append(brand)
                continue

            if args.action == "compile":
                try:
                    manifest = collect_brand_artifacts(
                        brand, board, brand_ver, timestamp, duration_seconds=round(brand_duration, 1)
                    )
                    brand_manifests.append(manifest)
                    log_success(f"Brand '{brand}' compiled and packaged successfully into dist/{brand}/ in {format_duration(brand_duration)}")
                except Exception as e:
                    log_error(f"Failed to collect artifacts for {brand}: {e}")
                    failed_brands.append(brand)
            else:
                log_success(f"Action '{args.action}' completed for brand '{brand}' in {format_duration(brand_duration)}")

        # 7. Generate factory NVS binary and write global manifest if compiling
        if args.action == "compile":
            board_yaml = REPO_ROOT / "yaml" / "board" / f"{board}.yaml"
            if board_yaml.exists():
                try:
                    generate_nvs_binary(board, tag=args.tag)
                except Exception as e:
                    log_warn(f"Warning: Failed to generate factory NVS binary: {e}")

            if brand_manifests:
                write_global_release_manifest(brand_manifests)
    finally:
        total_duration = time.monotonic() - pipeline_start
        if lock:
            lock.release()
        record_last_action(
            action=args.action,
            brand=args.brand,
            board=board,
            status="FAILED" if failed_brands else "SUCCESS",
            duration_sec=total_duration,
        )

    if failed_brands:
        log_error(f"\nThe following brand build(s) failed after {format_duration(total_duration)}: {', '.join(failed_brands)}")
        return 1

    log_success(f"All requested firmware builds completed successfully in {format_duration(total_duration)}!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
