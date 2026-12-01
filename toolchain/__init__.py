"""
OpenHVAC Firmware Core Toolchain
--------------------------------
Shared zero-dependency Python build engine for configuration composition,
board profile loading, brand discovery, and Docker-based compilation.
"""

from .binary_inspector import (
    inspect_binary,
    print_binary_info,
)
from .boards import (
    BOARD_DIR,
    get_available_boards,
    get_board_metadata,
    load_board_profile,
)
from .brands import (
    BRANDS_DIR,
    get_available_brands,
    get_brand_display_metadata,
    get_brand_driver_info,
)
from .colors import (
    Colors,
    ensure_utf8_stdio,
    log_error,
    log_info,
    log_success,
    log_warn,
)
from .composer import compose_target
from .config import (
    BUILD_DIR,
    CONFIGS_DIR,
    DIST_DIR,
    REPO_ROOT,
    YAML_ROOT,
    resolve_firmware_version,
)
from .docker_runner import (
    check_docker_environment,
    run_esphome_in_docker,
)
from .execution import (
    managed_build_lock,
    print_preflight_banner,
    resolve_board_target,
    resolve_brand_targets,
)
from .git_tracker import (
    get_git_branch,
    get_git_commit_hash,
    get_git_tag,
    is_git_dirty,
    sync_build_info_header,
)
from .lock import (
    BuildLock,
    record_last_action,
)
from .memory_analyzer import (
    analyze_memory,
    format_memory_tile,
    generate_memory_map_file,
    print_memory_tile,
)
from .semver import (
    bump_version,
    parse_semver,
)

# Version of the public toolchain surface used by the separate openhvac-production tooling.
# Bump only on a breaking change to that surface (renamed or removed symbol, changed meaning).
TOOLCHAIN_API = 1

# Every entry point (build.py, production tooling, unittest discovery) imports this package first.
ensure_utf8_stdio()

__all__ = [
    "TOOLCHAIN_API",
    "BOARD_DIR",
    "BRANDS_DIR",
    "BUILD_DIR",
    "CONFIGS_DIR",
    "DIST_DIR",
    "REPO_ROOT",
    "YAML_ROOT",
    "BuildLock",
    "Colors",
    "ensure_utf8_stdio",
    "analyze_memory",
    "bump_version",
    "check_docker_environment",
    "compose_target",
    "format_memory_tile",
    "generate_memory_map_file",
    "get_available_boards",
    "get_available_brands",
    "get_board_metadata",
    "get_brand_display_metadata",
    "get_brand_driver_info",
    "get_git_branch",
    "get_git_commit_hash",
    "get_git_tag",
    "inspect_binary",
    "is_git_dirty",
    "load_board_profile",
    "log_error",
    "log_info",
    "log_success",
    "log_warn",
    "managed_build_lock",
    "parse_semver",
    "print_binary_info",
    "print_memory_tile",
    "print_preflight_banner",
    "record_last_action",
    "resolve_board_target",
    "resolve_brand_targets",
    "resolve_firmware_version",
    "run_esphome_in_docker",
    "sync_build_info_header",
]
