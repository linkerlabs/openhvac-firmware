"""Docker environment pre-flight validator and process runner."""

import shutil
import subprocess
import sys
from pathlib import Path
from .colors import Colors, log_error, log_warn
from .config import REPO_ROOT, DEFAULT_DOCKER_IMAGE, DEFAULT_ESPHOME_TAG, CACHE_VOLUME_NAME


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
            details = result.stderr.strip() or "Connection to Docker daemon refused."
            log_error(f"Details from Docker: {details}")
            log_error("Please start Docker Desktop and wait until it reports 'Engine running'.")
            sys.exit(1)
    except subprocess.TimeoutExpired:
        log_error("Docker daemon check timed out after 10 seconds.")
        log_error("Docker Desktop may still be booting or is unresponsive. Please check Docker Desktop.")
        sys.exit(1)
    except Exception as e:
        log_error(f"Unexpected error while communicating with Docker: {e}")
        sys.exit(1)


def sanitize_corrupted_build_artifacts(search_root: Path = None) -> int:
    """
    Scans the build directory for zero-filled, truncated, or invalid build artifacts
    left behind by aborted or interrupted compiler runs (e.g. cancellations/SIGINT).
    
    Validates binary magic headers:
      - .obj / .o: Must start with b'\x7fELF'
      - .gch     : Must start with b'gpch'
      - .a       : Must start with b'!<arch>\n'
    
    Removes invalid artifacts so Ninja and the linker never choke on corrupt files.
    Returns the number of corrupted files removed.
    """
    root = search_root or (REPO_ROOT / ".build")
    if not root.exists():
        return 0

    MAGIC_SIGNATURES = {
        (".obj", ".o"): (4, b"\x7fELF"),
        (".gch",): (4, b"gpch"),
        (".a",): (8, b"!<arch>\n"),
    }

    corrupt_files = []
    for path in root.rglob("*"):
        if not path.is_file():
            continue
        ext = path.suffix.lower()
        for extensions, (magic_len, expected_magic) in MAGIC_SIGNATURES.items():
            if ext in extensions:
                try:
                    with open(path, "rb") as f:
                        header = f.read(magic_len)
                        if len(header) < magic_len or header != expected_magic:
                            corrupt_files.append(path)
                except Exception:
                    corrupt_files.append(path)
                break

    for p in corrupt_files:
        try:
            p.unlink()
            log_warn(f"Sanitized corrupt/truncated build artifact: {p.relative_to(REPO_ROOT)}")
        except Exception:
            pass

    # Invalidate any static archives and stale ninja dependency caches in this root if corrupted objects were purged
    if corrupt_files:
        for archive in root.rglob("*.a"):
            try:
                archive.unlink()
                log_warn(f"Invalidated archive to force clean relink: {archive.relative_to(REPO_ROOT)}")
            except Exception:
                pass

        # Purge .ninja_deps if present to force Ninja to rebuild its internal dependency graph
        for ninja_deps in root.rglob(".ninja_deps"):
            try:
                ninja_deps.unlink()
                log_warn(f"Reset stale Ninja dependency index: {ninja_deps.relative_to(REPO_ROOT)}")
            except Exception:
                pass

    return len(corrupt_files)


def run_esphome_in_docker(config_file: Path, action: str, tag: str = DEFAULT_ESPHOME_TAG) -> int:
    """Runs ESPHome inside official Docker container with persistent cache and ccache acceleration."""
    # Scope artifact sanitization to the specific target brand to preserve other brands' caches
    brand_prefix = config_file.stem.split("-")[0]
    target_build_dir = REPO_ROOT / ".build" / "configs" / ".esphome" / "build" / f"openhvac-{brand_prefix}"
    sanitize_target = target_build_dir if target_build_dir.exists() else None

    # Pre-build artifact hygiene: sweep for zero-padded / truncated objects from aborted runs
    sanitize_corrupted_build_artifacts(sanitize_target)

    config_rel = config_file.relative_to(REPO_ROOT).as_posix()
    docker_image = f"{DEFAULT_DOCKER_IMAGE}:{tag}"

    cmd = [
        "docker", "run", "--rm",
        "--init",
        "-v", f"{REPO_ROOT}:/config",
        "-v", f"{CACHE_VOLUME_NAME}:/cache",
        "-e", "CCACHE_DIR=/cache/ccache",
        "-e", "CCACHE_BASEDIR=/config",
        "-e", "CCACHE_MAXSIZE=5G",
        "-e", "CCACHE_NOHASHDIR=1",
        "-e", "CCACHE_COMPILERCHECK=content",
        "-e", "CCACHE_SLOPPINESS=pch_defines,time_macros",
        "-e", "ESPHOME_CCACHE_ENABLE=1",
        "-w", "/config",
        docker_image,
        action,
        config_rel,
    ]

    try:
        proc = subprocess.Popen(cmd)
        returncode = proc.wait()
        if returncode != 0 and sanitize_target and sanitize_target.exists():
            # If the build failed or was interrupted, sweep immediately to avoid leaving partial artifacts
            sanitize_corrupted_build_artifacts(sanitize_target)
        return returncode
    except KeyboardInterrupt:
        log_warn("Build cancelled by user (Ctrl+C). Terminating container...")
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
        if sanitize_target and sanitize_target.exists():
            sanitize_corrupted_build_artifacts(sanitize_target)
        return 130


def get_ccache_stats(tag: str = DEFAULT_ESPHOME_TAG) -> str:
    """Retrieves ccache statistics from the persistent Docker volume."""
    docker_image = f"{DEFAULT_DOCKER_IMAGE}:{tag}"
    cmd = [
        "docker", "run", "--rm",
        "-v", f"{CACHE_VOLUME_NAME}:/cache",
        "-e", "CCACHE_DIR=/cache/ccache",
        "--entrypoint", "/bin/bash",
        docker_image,
        "-c", "ccache -s",
    ]
    try:
        res = subprocess.run(
            cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            timeout=15,
        )
        return res.stdout.strip()
    except Exception as e:
        return f"Could not retrieve ccache statistics: {e}"


def clear_ccache(tag: str = DEFAULT_ESPHOME_TAG) -> bool:
    """Clears the compiler cache and resets statistics in the persistent volume."""
    docker_image = f"{DEFAULT_DOCKER_IMAGE}:{tag}"
    cmd = [
        "docker", "run", "--rm",
        "-v", f"{CACHE_VOLUME_NAME}:/cache",
        "-e", "CCACHE_DIR=/cache/ccache",
        "--entrypoint", "/bin/bash",
        docker_image,
        "-c", "ccache -C -z",
    ]
    try:
        res = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=15)
        return res.returncode == 0
    except Exception:
        return False
