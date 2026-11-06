#!/usr/bin/env python3
"""
OpenHVAC Firmware Build Orchestrator
------------------------------------
Zero-dependency, cross-platform CLI tool to compile, validate, and package
OpenHVAC firmware targets using official ESPHome Docker containers.
"""

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
from datetime import datetime, timezone
from pathlib import Path

# Paths
REPO_ROOT = Path(__file__).resolve().parent
TARGETS_DIR = REPO_ROOT / "targets"
DIST_DIR = REPO_ROOT / "dist"
DEFAULT_DOCKER_IMAGE = "ghcr.io/esphome/esphome"
DEFAULT_ESPHOME_TAG = "stable"
CACHE_VOLUME_NAME = "openhvac_cache"

# Terminal Colors
class Colors:
    CYAN = "\033[96m"
    GREEN = "\033[92m"
    YELLOW = "\033[93m"
    RED = "\033[91m"
    GRAY = "\033[90m"
    BOLD = "\033[1m"
    RESET = "\033[0m"

    @classmethod
    def disable(cls):
        cls.CYAN = ""
        cls.GREEN = ""
        cls.YELLOW = ""
        cls.RED = ""
        cls.GRAY = ""
        cls.BOLD = ""
        cls.RESET = ""


def check_terminal_colors():
    if not sys.stdout.isatty() or os.name == "nt" and "WT_SESSION" not in os.environ and "TERM" not in os.environ:
        # Enable virtual terminal processing on Windows if supported
        if os.name == "nt":
            try:
                import ctypes
                kernel32 = ctypes.windll.kernel32
                kernel32.SetConsoleMode(kernel32.GetStdHandle(-11), 7)
            except Exception:
                Colors.disable()


def log_info(msg: str):
    print(f"{Colors.CYAN}[INFO]{Colors.RESET} {msg}")


def log_success(msg: str):
    print(f"{Colors.GREEN}[SUCCESS]{Colors.RESET} {msg}")


def log_warn(msg: str):
    print(f"{Colors.YELLOW}[WARN]{Colors.RESET} {msg}")


def log_error(msg: str):
    print(f"{Colors.RED}[ERROR]{Colors.RESET} {msg}", file=sys.stderr)


def get_available_targets() -> list[str]:
    """Returns a list of target names found under targets/*.yaml"""
    if not TARGETS_DIR.exists():
        return []
    return sorted(p.stem for p in TARGETS_DIR.glob("*.yaml"))


def check_docker_environment() -> None:
    """Pre-flight check verifying Docker CLI and Docker daemon health."""
    # 1. Check if docker CLI exists
    if shutil.which("docker") is None:
        log_error("Docker CLI is not installed or not found in system PATH!")
        log_error("Please install Docker Desktop: https://www.docker.com/products/docker-desktop/")
        sys.exit(1)

    # 2. Check if Docker daemon is running
    try:
        result = subprocess.run(
            ["docker", "info"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.PIPE,
            text=True,
            timeout=10,
        )
        if result.returncode != 0:
            log_error("Docker daemon is not running or not responding!")
            log_error("Details from Docker: " + (result.stderr.strip() or "Connection refused."))
            log_error("Please start Docker Desktop and wait until it reports 'Engine running'.")
            sys.exit(1)
    except subprocess.TimeoutExpired:
        log_error("Docker daemon check timed out after 10 seconds.")
        log_error("Docker Desktop may still be starting or unresponsive. Please verify its status.")
        sys.exit(1)
    except Exception as e:
        log_error(f"Unexpected error while communicating with Docker: {e}")
        sys.exit(1)


def compute_sha256(filepath: Path) -> str:
    """Computes SHA-256 hash of a file."""
    sha256 = hashlib.sha256()
    with open(filepath, "rb") as f:
        while chunk := f.read(65536):
            sha256.update(chunk)
    return sha256.hexdigest()


def run_docker_esphome(target_name: str, action: str, tag: str) -> int:
    """Executes ESPHome inside the official Docker container with persistent caching."""
    target_rel = f"targets/{target_name}.yaml"
    target_abs = REPO_ROOT / target_rel

    if not target_abs.exists():
        log_error(f"Target file not found: {target_rel}")
        available = get_available_targets()
        if available:
            print(f"Available targets: {', '.join(available)}")
        sys.exit(1)

    docker_image = f"{DEFAULT_DOCKER_IMAGE}:{tag}"

    cmd = [
        "docker", "run", "--rm",
        "-v", f"{REPO_ROOT}:/config",
        "-v", f"{CACHE_VOLUME_NAME}:/cache",
        "-w", "/config",
        docker_image,
        action,
        target_rel,
    ]

    print(f"\n{Colors.BOLD}{'=' * 60}{Colors.RESET}")
    print(f"{Colors.BOLD}OpenHVAC Build Runner{Colors.RESET}")
    print(f"Target : {Colors.GREEN}{target_name}{Colors.RESET} ({target_rel})")
    print(f"Action : {Colors.GREEN}{action}{Colors.RESET}")
    print(f"Image  : {Colors.CYAN}{docker_image}{Colors.RESET}")
    print(f"Cache  : {Colors.GRAY}docker volume '{CACHE_VOLUME_NAME}'{Colors.RESET}")
    print(f"{Colors.BOLD}{'=' * 60}{Colors.RESET}\n")

    try:
        proc = subprocess.Popen(cmd)
        returncode = proc.wait()
        return returncode
    except KeyboardInterrupt:
        log_warn("Build cancelled by user (Ctrl+C). Terminating container...")
        proc.terminate()
        proc.wait()
        return 130


def collect_artifacts(target_name: str) -> list[dict]:
    """Finds and copies compiled .bin files to dist/ with SHA256 checksums."""
    DIST_DIR.mkdir(parents=True, exist_ok=True)

    # Search for compiled binaries in .esphome build folders
    search_dirs = [
        REPO_ROOT / "targets" / ".esphome" / "build",
        REPO_ROOT / ".esphome" / "build",
    ]

    exported = []

    for sdir in search_dirs:
        if not sdir.exists():
            continue
        for bin_file in sdir.glob("**/firmware*.bin"):
            dest_filename = f"{target_name}-{bin_file.name}"
            dest_path = DIST_DIR / dest_filename
            shutil.copy2(bin_file, dest_path)

            file_size = dest_path.stat().st_size
            sha256 = compute_sha256(dest_path)

            exported.append({
                "target": target_name,
                "filename": dest_filename,
                "path": str(dest_path),
                "size_bytes": file_size,
                "sha256": sha256,
            })

    return exported


def write_release_manifest(all_artifacts: list[dict]):
    """Writes SHA256SUMS.txt and manifest.json into dist/"""
    if not all_artifacts:
        return

    # 1. Write SHA256SUMS.txt
    sha_file = DIST_DIR / "SHA256SUMS.txt"
    with open(sha_file, "w", encoding="utf-8") as f:
        for art in all_artifacts:
            f.write(f"{art['sha256']}  {art['filename']}\n")

    # 2. Write manifest.json
    manifest_file = DIST_DIR / "manifest.json"
    manifest_data = {
        "generated_at": datetime.now(timezone.utc).isoformat(),
        "artifacts": all_artifacts,
    }
    with open(manifest_file, "w", encoding="utf-8") as f:
        json.dump(manifest_data, f, indent=2)

    print(f"\n{Colors.BOLD}--- Release Artifacts in dist/ ---{Colors.RESET}")
    for art in all_artifacts:
        size_kb = art["size_bytes"] / 1024
        print(f"  * {Colors.GREEN}{art['filename']:<45}{Colors.RESET} ({size_kb:6.1f} KB) - SHA256: {Colors.GRAY}{art['sha256'][:16]}...{Colors.RESET}")

    print(f"\n  Manifest: {Colors.CYAN}dist/manifest.json{Colors.RESET}")
    print(f"  Checksums: {Colors.CYAN}dist/SHA256SUMS.txt{Colors.RESET}")


def main():
    check_terminal_colors()

    parser = argparse.ArgumentParser(
        description="OpenHVAC Firmware Build Orchestrator (Docker)",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""
Examples:
  python build.py                                # Compile default (mitsubishi-rev1_0)
  python build.py -t mitsubishi-rev1_0 -a config  # Validate YAML config
  python build.py --all                          # Compile all targets in targets/
  python build.py --list                         # List available targets
  python build.py --clean                        # Clean dist/ and .esphome/
        """
    )

    parser.add_argument(
        "-t", "--target",
        default="mitsubishi-rev1_0",
        help="Target name under targets/ (default: mitsubishi-rev1_0)",
    )
    parser.add_argument(
        "-a", "--action",
        choices=["compile", "config", "clean"],
        default="compile",
        help="ESPHome action to execute (default: compile)",
    )
    parser.add_argument(
        "--all",
        action="store_true",
        help="Build all available targets under targets/ sequentially",
    )
    parser.add_argument(
        "-l", "--list",
        action="store_true",
        help="List available firmware targets and exit",
    )
    parser.add_argument(
        "--clean",
        action="store_true",
        help="Clean the dist/ directory and local .esphome build files",
    )
    parser.add_argument(
        "--tag",
        default=DEFAULT_ESPHOME_TAG,
        help=f"ESPHome docker tag (default: {DEFAULT_ESPHOME_TAG})",
    )

    args = parser.parse_args()

    # Clean action
    if args.clean:
        log_info("Cleaning build artifacts...")
        if DIST_DIR.exists():
            shutil.rmtree(DIST_DIR)
            log_success("Removed dist/")
        for esphome_dir in REPO_ROOT.glob("**/targets/.esphome"):
            if esphome_dir.exists():
                shutil.rmtree(esphome_dir)
                log_success(f"Removed {esphome_dir.relative_to(REPO_ROOT)}")
        log_success("Clean complete.")
        return 0

    # List action
    if args.list:
        targets = get_available_targets()
        print(f"\n{Colors.BOLD}Available OpenHVAC Targets:{Colors.RESET}")
        for t in targets:
            print(f"  - {Colors.GREEN}{t}{Colors.RESET} (targets/{t}.yaml)")
        print()
        return 0

    # Pre-flight check: Docker CLI and Daemon
    check_docker_environment()

    # Determine targets to build
    targets_to_build = []
    if args.all:
        targets_to_build = get_available_targets()
        if not targets_to_build:
            log_error("No target configurations found in targets/")
            return 1
        log_info(f"Batch mode enabled: Building {len(targets_to_build)} target(s): {', '.join(targets_to_build)}")
    else:
        # Strip path or .yaml extension if provided by user
        clean_target = Path(args.target).stem
        targets_to_build = [clean_target]

    all_exported_artifacts = []
    failed_targets = []

    for target in targets_to_build:
        code = run_docker_esphome(target, args.action, args.tag)
        if code != 0:
            log_error(f"Build failed for target '{target}' with exit code {code}")
            failed_targets.append(target)
            if not args.all:
                return code
            continue

        if args.action == "compile":
            artifacts = collect_artifacts(target)
            all_exported_artifacts.extend(artifacts)
            log_success(f"Target '{target}' compiled successfully!")

    if args.action == "compile" and all_exported_artifacts:
        write_release_manifest(all_exported_artifacts)

    if failed_targets:
        log_error(f"\nThe following target(s) failed: {', '.join(failed_targets)}")
        return 1

    log_success("All operations completed successfully!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
