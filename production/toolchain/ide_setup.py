"""IDE setup & LSP configuration generator for OpenHVAC."""

import json
import os
import subprocess
import sys
from pathlib import Path

from .colors import (
    Colors,
    log_error,
    log_info,
    log_success,
    log_warn,
)
from .config import (
    CACHE_VOLUME_NAME,
    DEFAULT_ESPHOME_TAG,
    ESPHOME_BUILD_ROOT,
    REPO_ROOT,
)
from .docker_runner import check_docker_environment


def sync_headers_from_docker(tag: str = DEFAULT_ESPHOME_TAG) -> bool:
    """
    Syncs essential C++ toolchain and ESP-IDF SDK headers from the persistent
    Docker cache volume into .esphome/ so host-based language servers (clangd)
    can index all embedded symbols without running inside a container.
    """
    log_info("Syncing embedded toolchain & ESP-IDF headers from Docker cache...")

    # Shell script executed inside a lightweight container mounting the cache volume
    sync_script = r"""
set -e
mkdir -p /host/.esphome/toolchain/include

# 1. Sync C++ STL and libc sys-includes from Xtensa toolchain (if not already present)
if [ ! -d /host/.esphome/toolchain/include/c++ ]; then
    TOOLCHAIN_INC=$(find /cache/idf/tools/xtensa-esp-elf -name "c++" -type d 2>/dev/null | head -n 1)
    if [ -n "$TOOLCHAIN_INC" ]; then
        PARENT=$(dirname $(dirname "$TOOLCHAIN_INC"))
        cp -r "$PARENT"/* /host/.esphome/toolchain/include/ 2>/dev/null || true
    fi
fi

# 2. Sync essential ESP-IDF framework headers (include, register, platform_include only)
IDF_VER=$(ls /cache/idf/frameworks 2>/dev/null | head -n 1 || echo "5.5.6")
IDF_COMP="/cache/idf/frameworks/$IDF_VER/components"
HOST_COMP="/host/.esphome/idf/frameworks/$IDF_VER/components"

for comp in esp_system nvs_flash hal soc esp_driver_uart esp_common freertos newlib driver; do
    if [ -d "$IDF_COMP/$comp" ]; then
        for inc in include register platform_include; do
            if [ -d "$IDF_COMP/$comp/$inc" ]; then
                mkdir -p "$HOST_COMP/$comp/$inc"
                cp -r "$IDF_COMP/$comp/$inc"/* "$HOST_COMP/$comp/$inc/" 2>/dev/null || true
            fi
        done
        if [ -d "$IDF_COMP/$comp/esp32" ]; then
            for inc in include register; do
                if [ -d "$IDF_COMP/$comp/esp32/$inc" ]; then
                    mkdir -p "$HOST_COMP/$comp/esp32/$inc"
                    cp -r "$IDF_COMP/$comp/esp32/$inc"/* "$HOST_COMP/$comp/esp32/$inc/" 2>/dev/null || true
                fi
            done
        fi
        if [ -d "$IDF_COMP/$comp/FreeRTOS-Kernel/include" ]; then
            mkdir -p "$HOST_COMP/$comp/FreeRTOS-Kernel/include"
            cp -r "$IDF_COMP/$comp/FreeRTOS-Kernel/include"/* "$HOST_COMP/$comp/FreeRTOS-Kernel/include/" 2>/dev/null || true
        fi
    fi
done
"""

    host_posix = REPO_ROOT.as_posix()
    cmd = [
        "docker", "run", "--rm",
        "-v", f"{CACHE_VOLUME_NAME}:/cache",
        "-v", f"{host_posix}:/host",
        "alpine",
        "sh", "-c", sync_script,
    ]

    try:
        res = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
        if res.returncode != 0:
            log_warn(f"Header sync warning: {res.stderr.strip()}")
            return False
        return True
    except Exception as e:
        log_error(f"Failed to sync headers from Docker cache: {e}")
        return False


def generate_compile_flags() -> Path:
    """
    Generates compile_flags.txt in the repository root.
    All relative -I paths resolve strictly relative to the project root in LLVM clangd.
    """
    flags = [
        "-xc++",
        "-std=c++17",
        "-DUSE_ESP32",
        "-DUSE_ARDUINO",
        "-DUSE_ESP32_FRAMEWORK_ARDUINO",
        "-DESPHOME_LOG_LEVEL=ESPHOME_LOG_LEVEL_INFO",
    ]

    includes = []

    # 1. Local component directories
    components_dir = REPO_ROOT / "components"
    if components_dir.exists():
        for comp in components_dir.iterdir():
            if comp.is_dir() and not comp.name.startswith("."):
                includes.append(f"components/{comp.name}")

    # 2. Build directories from ESPHome
    build_root = ESPHOME_BUILD_ROOT
    if build_root.exists():
        for bdir in build_root.iterdir():
            if bdir.is_dir():
                src_dir = bdir / "src"
                if src_dir.exists():
                    includes.append(src_dir.relative_to(REPO_ROOT).as_posix())
                managed = bdir / "managed_components"
                if managed.exists():
                    arduino_core = managed / "espressif__arduino-esp32" / "cores" / "esp32"
                    if arduino_core.exists():
                        includes.append(arduino_core.relative_to(REPO_ROOT).as_posix())
                    arduino_var = managed / "espressif__arduino-esp32" / "variants" / "esp32"
                    if arduino_var.exists():
                        includes.append(arduino_var.relative_to(REPO_ROOT).as_posix())
                break  # One brand's ESPHome core is sufficient for symbol resolution

    # 3. Toolchain C++ & C headers in .esphome/toolchain/include
    tc_dir = REPO_ROOT / ".esphome" / "toolchain" / "include"
    if tc_dir.exists():
        cxx_dirs = list((tc_dir / "c++").glob("*"))
        if cxx_dirs:
            ver_dir = cxx_dirs[0]
            includes.append(ver_dir.relative_to(REPO_ROOT).as_posix())
            for arch in ver_dir.iterdir():
                if arch.is_dir():
                    includes.append(arch.relative_to(REPO_ROOT).as_posix())
        includes.append(tc_dir.relative_to(REPO_ROOT).as_posix())

    # 4. ESP-IDF framework headers in .esphome/idf/frameworks/*/components
    idf_root = REPO_ROOT / ".esphome" / "idf" / "frameworks"
    if idf_root.exists():
        for idf_ver in idf_root.iterdir():
            comp_dir = idf_ver / "components"
            if comp_dir.exists():
                for comp in comp_dir.iterdir():
                    if not comp.is_dir():
                        continue
                    # Check standard include patterns
                    candidates = [
                        comp / "include",
                        comp / "register",
                        comp / "platform_include",
                        comp / "esp32" / "include",
                        comp / "esp32" / "register",
                        comp / "FreeRTOS-Kernel" / "include",
                        comp / "config" / "include",
                    ]
                    for cand in candidates:
                        if cand.exists():
                            includes.append(cand.relative_to(REPO_ROOT).as_posix())

    # Deduplicate while preserving order
    seen = set()
    unique_includes = []
    for inc in includes:
        if inc not in seen:
            seen.add(inc)
            unique_includes.append(inc)

    for inc in unique_includes:
        flags.append(f"-I{inc}")

    out_file = REPO_ROOT / "compile_flags.txt"
    with open(out_file, "w", encoding="utf-8") as f:
        f.write("\n".join(flags) + "\n")

    return out_file


def update_vscode_settings() -> None:
    """Configures .vscode/settings.json to treat .h files as C++ in VS Code."""
    vscode_dir = REPO_ROOT / ".vscode"
    vscode_dir.mkdir(exist_ok=True)
    settings_file = vscode_dir / "settings.json"

    data = {}
    if settings_file.exists():
        try:
            with open(settings_file, "r", encoding="utf-8") as f:
                data = json.load(f)
        except Exception:
            data = {}

    associations = data.get("files.associations", {})
    associations["*.h"] = "cpp"
    data["files.associations"] = associations

    with open(settings_file, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=4)


def setup_ide_environment(tag: str = DEFAULT_ESPHOME_TAG) -> int:
    """
    Main entry point for `python build.py --ide`.
    Configures VS Code / clangd for native host development without false positives.
    """
    print(f"\n{Colors.BOLD}================================================================={Colors.RESET}")
    print(f"{Colors.BOLD}OpenHVAC IDE & Language Server (clangd) Setup{Colors.RESET}")
    print(f"{Colors.BOLD}================================================================={Colors.RESET}\n")

    check_docker_environment(tag)

    # 1. Sync SDK & toolchain headers from Docker cache
    if not sync_headers_from_docker(tag):
        log_warn("Could not sync all headers from Docker cache. Generating flags with available headers.")

    # 2. Generate compile_flags.txt
    flags_path = generate_compile_flags()
    log_success(f"Generated root compilation database: {flags_path.name}")

    # 3. Ensure VS Code settings associate .h as C++
    update_vscode_settings()
    log_success("Configured .vscode/settings.json ('.h' files mapped to C++)")

    print(f"\n{Colors.GREEN}{Colors.BOLD}[SUCCESS] IDE environment configured successfully!{Colors.RESET}")
    print(f"To reload diagnostics in VS Code: press {Colors.BOLD}Ctrl+Shift+P{Colors.RESET} and run {Colors.CYAN}'clangd: Restart language server'{Colors.RESET}.\n")
    return 0
