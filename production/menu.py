#!/usr/bin/env python3
"""
OpenHVAC Production Control Console (Interactive TUI)
-----------------------------------------------------
Interactive, menu-driven CLI for LinkerLabs factory test jigs, QA engineers,
and automated fleet release management.
"""

import os
import subprocess
import sys
import time
from pathlib import Path

# Add production root to sys.path
_PROD_ROOT = Path(__file__).resolve().parent
if str(_PROD_ROOT) not in sys.path:
    sys.path.insert(0, str(_PROD_ROOT))

from toolchain.colors import (
    Colors,
    init_terminal_colors,
    log_error,
    log_info,
    log_success,
    log_warn,
)
from toolchain.config import (
    DIST_DIR,
    REPO_ROOT,
    get_available_boards,
    get_available_brands,
    get_available_experimental_brands,
    get_board_metadata,
    get_brand_driver_info,
    get_git_commit_hash,
    resolve_default_board,
    resolve_firmware_version,
)
from toolchain.binary_inspector import (
    print_binary_info,
)
from toolchain.docker_runner import (
    clear_ccache,
    get_ccache_stats,
)
from toolchain.lock import (
    load_last_action,
    record_last_action,
)
from toolchain.nvs_generator import (
    generate_nvs_binary,
    verify_hardware_identity,
)


def clear_screen():
    os.system("cls" if os.name == "nt" else "clear")


def pause():
    try:
        input(f"\n{Colors.GRAY}Press [Enter] to return to menu...{Colors.RESET}")
    except (KeyboardInterrupt, EOFError):
        pass


class ProductionConsole:
    def __init__(self):
        init_terminal_colors()
        self.available_brands = get_available_brands()
        self.available_boards = get_available_boards()
        self.selected_brand = "all"
        self.selected_board = resolve_default_board()
        self.build_script = _PROD_ROOT / "build_production.py"

    def render_tracking_card(self):
        """Displays the persistent last action tracking card on the main dashboard."""
        last = load_last_action()
        print(f"  ┌─ {Colors.BOLD}[LAST ACTION TRACKING CARD]{Colors.RESET} ───────────────────────────────────────┐")
        if not last:
            print(f"  │  Action    : {Colors.GRAY}None recorded yet{Colors.RESET}{' ' * 42}│")
            print(f"  │  Status    : {Colors.GREEN}System Ready{Colors.RESET}{' ' * 47}│")
        else:
            act = last.get("action", "unknown").upper()
            tgt_brand = last.get("brand", "all").upper()
            tgt_board = last.get("board", "rev1_0")
            target_str = f"{tgt_brand} (Board: {tgt_board})"
            status = last.get("status", "UNKNOWN")
            ts = last.get("timestamp", "")
            dur = last.get("duration_sec", 0.0)

            status_color = Colors.GREEN if "SUCCESS" in status else Colors.RED
            status_text = f"{status} in {dur:.1f}s" if dur > 0 else status

            print(f"  │  Action    : {Colors.BOLD}{act:<58}{Colors.RESET}│")
            print(f"  │  Target    : {target_str:<58}│")
            print(f"  │  Status    : {status_color}{status_text:<58}{Colors.RESET}│")
            print(f"  │  Timestamp : {Colors.GRAY}{ts:<58}{Colors.RESET}│")
        print(f"  └────────────────────────────────────────────────────────────────────────┘")

    def run_build_action(self, action: str, extra_args: list[str] = None):
        """Executes build_production.py with current selection and streams output."""
        start_time = time.monotonic()
        cmd = [
            sys.executable,
            str(self.build_script),
            "--brand", self.selected_brand,
            "--board", self.selected_board,
            "-a", action,
            "-y",  # Non-interactive confirmation inside sub-process
        ]
        if extra_args:
            cmd.extend(extra_args)

        print(f"\n{Colors.BOLD}{Colors.CYAN}>>> Executing:{Colors.RESET} {' '.join(cmd)}\n")
        try:
            ret = subprocess.run(cmd, cwd=REPO_ROOT).returncode
            duration = time.monotonic() - start_time
            if ret == 0:
                print(f"\n{Colors.GREEN}[SUCCESS] Action '{action}' completed successfully! ({duration:.1f}s){Colors.RESET}")
                record_last_action(
                    action=f"BUILD_{action.upper()}",
                    brand=self.selected_brand,
                    board=self.selected_board,
                    status="SUCCESS",
                    duration_sec=duration,
                )
            else:
                print(f"\n{Colors.RED}[FAILED] Action '{action}' exited with code {ret} ({duration:.1f}s){Colors.RESET}")
                record_last_action(
                    action=f"BUILD_{action.upper()}",
                    brand=self.selected_brand,
                    board=self.selected_board,
                    status=f"FAILED (code {ret})",
                    duration_sec=duration,
                )
        except Exception as e:
            duration = time.monotonic() - start_time
            print(f"\n{Colors.RED}[ERROR] Execution failed: {e}{Colors.RESET}")
            record_last_action(
                action=f"BUILD_{action.upper()}",
                brand=self.selected_brand,
                board=self.selected_board,
                status="ERROR",
                duration_sec=duration,
                details=str(e),
            )
        pause()

    def select_brand_menu(self):
        clear_screen()
        print(f"{Colors.BOLD}{Colors.CYAN}═══════════════════════════════════════════════════════════════{Colors.RESET}")
        print(f"{Colors.BOLD} Select HVAC Brand Target{Colors.RESET}")
        print(f"{Colors.BOLD}{Colors.CYAN}═══════════════════════════════════════════════════════════════{Colors.RESET}\n")

        options = ["all"] + self.available_brands
        for idx, brand in enumerate(options, 1):
            marker = " (Active)" if brand == self.selected_brand else ""
            if brand == "all":
                desc = "All Production Brands (Batch Target)"
            else:
                info = get_brand_driver_info(brand)
                desc = f"{info.get('hvac_brand_name', brand)} ({info.get('hvac_protocol_port', '')})"
            print(f"  [{idx}] {brand.ljust(15)} : {desc}{Colors.GREEN}{marker}{Colors.RESET}")

        exp_brands = get_available_experimental_brands()
        exp_start_idx = len(options) + 1
        if exp_brands:
            print(f"\n  {Colors.YELLOW}Experimental Brands:{Colors.RESET}")
            for idx, brand in enumerate(exp_brands, exp_start_idx):
                marker = " (Active)" if brand == self.selected_brand else ""
                print(f"  [{idx}] {brand.ljust(15)} [Experimental]{Colors.GREEN}{marker}{Colors.RESET}")

        print(f"\n  [0] Cancel / Keep '{self.selected_brand}'")
        choice = input(f"\n{Colors.BOLD}Select brand [0-{len(options) + len(exp_brands)}]: {Colors.RESET}").strip()
        if choice == "0" or not choice:
            return

        try:
            sel_idx = int(choice)
            if 1 <= sel_idx <= len(options):
                self.selected_brand = options[sel_idx - 1]
            elif exp_brands and exp_start_idx <= sel_idx < exp_start_idx + len(exp_brands):
                self.selected_brand = exp_brands[sel_idx - exp_start_idx]
            else:
                log_error("Invalid selection number.")
                pause()
        except ValueError:
            log_error("Please enter a valid number.")
            pause()

    def select_board_menu(self):
        clear_screen()
        print(f"{Colors.BOLD}{Colors.CYAN}═══════════════════════════════════════════════════════════════{Colors.RESET}")
        print(f"{Colors.BOLD} Select Hardware Board Profile{Colors.RESET}")
        print(f"{Colors.BOLD}{Colors.CYAN}═══════════════════════════════════════════════════════════════{Colors.RESET}\n")

        for idx, board in enumerate(self.available_boards, 1):
            marker = " (Active)" if board == self.selected_board else ""
            meta = get_board_metadata(board)
            sku = meta.get("hw_sku") or meta.get("board_name", board)
            rev = meta.get("board_rev", "1.0")
            print(f"  [{idx}] {board.ljust(12)} : SKU={sku} (Rev {rev}){Colors.GREEN}{marker}{Colors.RESET}")

        print(f"\n  [0] Cancel / Keep '{self.selected_board}'")
        choice = input(f"\n{Colors.BOLD}Select board [0-{len(self.available_boards)}]: {Colors.RESET}").strip()
        if choice == "0" or not choice:
            return

        try:
            sel_idx = int(choice)
            if 1 <= sel_idx <= len(self.available_boards):
                self.selected_board = self.available_boards[sel_idx - 1]
            else:
                log_error("Invalid selection number.")
                pause()
        except ValueError:
            log_error("Please enter a valid number.")
            pause()

    def generate_nvs_interactive(self):
        clear_screen()
        print(f"{Colors.BOLD}{Colors.CYAN}═══════════════════════════════════════════════════════════════{Colors.RESET}")
        print(f"{Colors.BOLD} Generate Factory Calibration NVS Binary{Colors.RESET}")
        print(f"{Colors.BOLD}{Colors.CYAN}═══════════════════════════════════════════════════════════════{Colors.RESET}\n")
        log_info(f"Target Hardware Board Profile: {self.selected_board}")

        start_time = time.monotonic()
        try:
            out_bin = generate_nvs_binary(self.selected_board)
            dur = time.monotonic() - start_time
            log_success(f"Generated: {out_bin}")
            record_last_action("GENERATE_NVS", "all", self.selected_board, "SUCCESS", dur)
        except Exception as e:
            dur = time.monotonic() - start_time
            log_error(f"Failed generating NVS binary: {e}")
            record_last_action("GENERATE_NVS", "all", self.selected_board, "FAILED", dur, str(e))
        pause()

    def inspect_binary_menu(self):
        clear_screen()
        print(f"{Colors.BOLD}{Colors.CYAN}═══════════════════════════════════════════════════════════════{Colors.RESET}")
        print(f"{Colors.BOLD} Inspect Embedded Firmware Binary Header{Colors.RESET}")
        print(f"{Colors.BOLD}{Colors.CYAN}═══════════════════════════════════════════════════════════════{Colors.RESET}\n")

        bins = sorted(DIST_DIR.rglob("*.bin")) if DIST_DIR.exists() else []
        if bins:
            print("Discovered binaries in dist/:")
            for idx, bpath in enumerate(bins, 1):
                rel = bpath.relative_to(REPO_ROOT)
                size_kb = bpath.stat().st_size / 1024.0
                print(f"  [{idx}] {rel} ({size_kb:.1f} KB)")
            print(f"  [{len(bins) + 1}] Enter custom file path")
            print("  [0] Back to Menu")

            choice = input(f"\nSelect binary to inspect [0-{len(bins) + 1}]: ").strip()
            if choice == "0" or not choice:
                return
            try:
                sel = int(choice)
                if 1 <= sel <= len(bins):
                    target_file = bins[sel - 1]
                elif sel == len(bins) + 1:
                    custom = input("Enter path to .bin file: ").strip()
                    target_file = Path(custom)
                else:
                    return
            except ValueError:
                return
        else:
            custom = input("No binaries found in dist/. Enter path to .bin file (or [Enter] to cancel): ").strip()
            if not custom:
                return
            target_file = Path(custom)

        if not target_file.exists():
            log_error(f"File not found: {target_file}")
        else:
            print()
            print_binary_info(target_file)
        pause()

    def verify_token_interactive(self):
        clear_screen()
        print(f"{Colors.BOLD}{Colors.CYAN}═══════════════════════════════════════════════════════════════{Colors.RESET}")
        print(f"{Colors.BOLD} Verify Silicon eFuse Cold-Boot Token{Colors.RESET}")
        print(f"{Colors.BOLD}{Colors.CYAN}═══════════════════════════════════════════════════════════════{Colors.RESET}\n")

        print("Example golden test vector: 434156480100001a2d016132\n")
        raw_token = input("Enter 24-character hex token (or hit [Enter] for test vector): ").strip()
        if not raw_token:
            raw_token = "434156480100001a2d016132"
            print(f"Using default test vector: {raw_token}")

        print()
        start_time = time.monotonic()
        success = verify_hardware_identity(raw_token)
        dur = time.monotonic() - start_time
        record_last_action(
            "VERIFY_EFUSE",
            "silicon",
            self.selected_board,
            "SUCCESS" if success == 0 else "FAILED",
            dur,
        )
        pause()

    def ccache_stats_interactive(self):
        clear_screen()
        print(f"{Colors.BOLD}{Colors.CYAN}═══════════════════════════════════════════════════════════════{Colors.RESET}")
        print(f"{Colors.BOLD} Compiler Cache (ccache) Management{Colors.RESET}")
        print(f"{Colors.BOLD}{Colors.CYAN}═══════════════════════════════════════════════════════════════{Colors.RESET}\n")

        stats = get_ccache_stats()
        print(stats)

        print("\nOptions:")
        print("  [1] Refresh Stats")
        print("  [2] Clear Compiler Cache Storage")
        print("  [0] Back to Main Menu")

        choice = input("\nSelect option [0-2]: ").strip()
        if choice == "2":
            clear_ccache()
            log_success("Compiler cache cleared.")
            pause()
        elif choice == "1":
            self.ccache_stats_interactive()

    def release_workflow_interactive(self):
        clear_screen()
        print(f"{Colors.BOLD}{Colors.CYAN}═══════════════════════════════════════════════════════════════{Colors.RESET}")
        print(f"{Colors.BOLD} Automated Monorepo Release Orchestrator{Colors.RESET}")
        print(f"{Colors.BOLD}{Colors.CYAN}═══════════════════════════════════════════════════════════════{Colors.RESET}\n")

        current_ver = resolve_firmware_version(self.selected_brand)
        print(f"Target Brand   : {Colors.CYAN}{self.selected_brand.upper()}{Colors.RESET}")
        print(f"Hardware Board : {Colors.CYAN}{self.selected_board}{Colors.RESET}")
        print(f"Active Version : {Colors.GREEN}v{current_ver}{Colors.RESET}\n")
        print("Select Release Bump:")
        print("  [1] Alpha  (e.g., 1.0.0 -> 1.0.0-alpha.1) - QA & early testing")
        print("  [2] Beta   (e.g., 1.0.0 -> 1.0.0-beta.1)  - Staging / field trial")
        print("  [3] RC     (e.g., 1.0.0 -> 1.0.0-rc.1)    - Release candidate")
        print("  [4] Patch  (e.g., 1.0.0 -> 1.0.1)         - Bug fixes & driver tweaks")
        print("  [5] Minor  (e.g., 1.0.0 -> 1.1.0)         - New features & protocols")
        print("  [6] Major  (e.g., 1.0.0 -> 2.0.0)         - Breaking changes")
        print("  [7] Custom Version String (e.g. 1.0.0-alpha.3)")
        print("  [8] Dry-Run Simulation (Preview release without tagging)")
        print("  [0] Cancel")

        choice = input("\nSelect release action [0-8]: ").strip()
        bump_map = {
            "1": "alpha",
            "2": "beta",
            "3": "rc",
            "4": "patch",
            "5": "minor",
            "6": "major",
        }

        bump_type = None
        is_dry_run = False

        if choice in bump_map:
            bump_type = bump_map[choice]
        elif choice == "7":
            custom = input("Enter custom version (e.g. 1.0.0-alpha.1): ").strip()
            if not custom:
                return
            bump_type = custom
        elif choice == "8":
            is_dry_run = True
            print("\nSelect bump type for Dry-Run:")
            print("  [1] Alpha")
            print("  [2] Beta")
            print("  [3] RC")
            print("  [4] Patch (Default)")
            print("  [5] Minor")
            print("  [6] Major")
            print("  [7] Custom Version")
            sub_choice = input("Select dry-run target [1-7, default: 4]: ").strip() or "4"
            if sub_choice in bump_map:
                bump_type = bump_map[sub_choice]
            elif sub_choice == "7":
                custom = input("Enter custom version for dry-run: ").strip()
                if not custom:
                    return
                bump_type = custom
            else:
                bump_type = "patch"
        elif choice == "0" or not choice:
            return
        else:
            log_error("Invalid selection.")
            pause()
            return

        cmd = [
            sys.executable,
            str(self.build_script),
            "--brand", self.selected_brand,
            "--board", self.selected_board,
            "--release", bump_type,
        ]
        if is_dry_run:
            cmd.append("--dry-run")

        print(f"\n{Colors.CYAN}Launching release: {' '.join(cmd)}{Colors.RESET}\n")
        subprocess.run(cmd, cwd=REPO_ROOT)
        pause()

    def sync_ha_interactive(self):
        clear_screen()
        from toolchain.sync_ha import sync_artifacts_to_ha
        start_time = time.monotonic()
        success = sync_artifacts_to_ha(target_version=resolve_firmware_version(self.selected_brand))
        dur = time.monotonic() - start_time
        record_last_action(
            "SYNC_HA",
            "all",
            self.selected_board,
            "SUCCESS" if success else "FAILED",
            dur,
        )
        pause()

    def run(self):
        while True:
            clear_screen()
            git_hash = get_git_commit_hash()
            current_ver = resolve_firmware_version(self.selected_brand)

            print(f"{Colors.BOLD}{Colors.CYAN}╔═══════════════════════════════════════════════════════════════════════════╗{Colors.RESET}")
            print(f"{Colors.BOLD}{Colors.CYAN}║       LINKERLABS OPENHVAC — PRODUCTION CONTROL & JIG CONSOLE              ║{Colors.RESET}")
            print(f"{Colors.BOLD}{Colors.CYAN}╚═══════════════════════════════════════════════════════════════════════════╝{Colors.RESET}")
            print(f"  Firmware Version : {Colors.BOLD}v{current_ver}{Colors.RESET} (commit: {git_hash})")
            print(f"  Active Target    : Brand={Colors.BOLD}{self.selected_brand.upper()}{Colors.RESET} | Board={Colors.BOLD}{self.selected_board}{Colors.RESET}")
            print(f"{Colors.CYAN}───────────────────────────────────────────────────────────────────────────{Colors.RESET}")
            self.render_tracking_card()
            print(f"{Colors.CYAN}───────────────────────────────────────────────────────────────────────────{Colors.RESET}")

            print(f"\n  {Colors.BOLD}[TARGET CONFIGURATION]{Colors.RESET}")
            print(f"    [1] Select Brand Target        [{self.selected_brand}]")
            print(f"    [2] Select Hardware Board      [{self.selected_board}]")

            print(f"\n  {Colors.BOLD}[BUILD & JIG PROVISIONING]{Colors.RESET}")
            print(f"    [3] Compile & Package Firmware (Factory Binary + NVS + Manifest)")
            print(f"    [4] Validate Configuration Only (-a config)")
            print(f"    [5] Generate Factory NVS Image (--nvs)")

            print(f"\n  {Colors.BOLD}[DIAGNOSTICS & SILICON QA]{Colors.RESET}")
            print(f"    [6] Inspect Embedded Binary Header (--inspect)")
            print(f"    [7] Verify Silicon eFuse Cold-Boot Token (--verify)")
            print(f"    [8] View Compiler Cache Statistics (--ccache)")

            print(f"\n  {Colors.BOLD}[DISTRIBUTION & FLEET RELEASES]{Colors.RESET}")
            print(f"    [9] Automated Monorepo Release Pipeline (--release)")
            print(f"   [10] Clean Build Artifacts (--clean)")
            print(f"   [11] Sync OTA Binaries to Home Assistant (--sync-ha)")

            print(f"\n    [0] Exit Console")
            print(f"{Colors.CYAN}───────────────────────────────────────────────────────────────────────────{Colors.RESET}")

            try:
                choice = input(f"{Colors.BOLD}Enter selection [0-11]: {Colors.RESET}").strip()
            except (KeyboardInterrupt, EOFError):
                print("\nExiting.")
                break

            if choice == "0":
                print(f"{Colors.CYAN}Exiting Production Console. Goodbye!{Colors.RESET}")
                break
            elif choice == "1":
                self.select_brand_menu()
            elif choice == "2":
                self.select_board_menu()
            elif choice == "3":
                self.run_build_action("compile")
            elif choice == "4":
                self.run_build_action("config")
            elif choice == "5":
                self.generate_nvs_interactive()
            elif choice == "6":
                self.inspect_binary_menu()
            elif choice == "7":
                self.verify_token_interactive()
            elif choice == "8":
                self.ccache_stats_interactive()
            elif choice == "9":
                self.release_workflow_interactive()
            elif choice == "10":
                self.run_build_action("clean", extra_args=["--clean"])
            elif choice == "11":
                self.sync_ha_interactive()


def main():
    console = ProductionConsole()
    console.run()


if __name__ == "__main__":
    main()
