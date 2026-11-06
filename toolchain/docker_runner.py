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


def run_esphome_in_docker(config_file: Path, action: str, tag: str = DEFAULT_ESPHOME_TAG) -> int:
    """Runs ESPHome inside official Docker container with persistent cache and ccache acceleration."""
    config_rel = config_file.relative_to(REPO_ROOT).as_posix()
    docker_image = f"{DEFAULT_DOCKER_IMAGE}:{tag}"

    cmd = [
        "docker", "run", "--rm",
        "-v", f"{REPO_ROOT}:/config",
        "-v", f"{CACHE_VOLUME_NAME}:/cache",
        "-e", "CCACHE_DIR=/cache/ccache",
        "-e", "CCACHE_BASEDIR=/config",
        "-e", "CCACHE_MAXSIZE=5G",
        "-e", "CCACHE_NOHASHDIR=1",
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
        return returncode
    except KeyboardInterrupt:
        log_warn("Build cancelled by user (Ctrl+C). Terminating container...")
        proc.terminate()
        proc.wait()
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
