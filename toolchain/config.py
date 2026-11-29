"""Configuration constants, filesystem layout, and pipeline metadata."""

from datetime import (
    datetime,
    timezone,
)
import os
from pathlib import Path

# Hardware Board Profile and YAML Parsing Engine
from .boards import (
    BOARD_DIR,
    get_available_boards,
    get_board_metadata,
    get_partition_offset,
    load_board_profile,
    parse_simple_yaml,
    parse_yaml_scalar,
    resolve_default_board,
)

# Brand Catalog and Driver Resolver
from .brands import (
    BRANDS_DIR,
    EXPERIMENTAL_DIR,
    get_available_brands,
    get_available_experimental_brands,
    get_brand_display_metadata,
    get_brand_driver_info,
    get_brand_version,
    resolve_brand_file,
    set_brand_version,
)

# Git Repository Tracking & Build Info Generator
from .git_tracker import (
    get_all_local_tags,
    get_git_branch,
    get_git_commit_hash,
    get_git_tag,
    is_git_dirty,
    sync_build_info_header,
)

# -----------------------------------------------------------------------------
# Filesystem Topology (Auto-detects parent firmware repo or local submodule)
# -----------------------------------------------------------------------------
_CURRENT_DIR = Path(__file__).resolve().parent.parent
if (_CURRENT_DIR / "yaml").exists():
    REPO_ROOT = _CURRENT_DIR
elif (_CURRENT_DIR.parent / "yaml").exists():
    REPO_ROOT = _CURRENT_DIR.parent
elif (_CURRENT_DIR / "openhvac-firmware" / "yaml").exists():
    REPO_ROOT = _CURRENT_DIR / "openhvac-firmware"
else:
    REPO_ROOT = _CURRENT_DIR

DIST_DIR_ENV_VAR = "OPENHVAC_DIST_DIR"


def resolve_main_worktree_root(repo_root: Path) -> Path:
    """Returns the root of the MAIN worktree when ``repo_root`` is a linked git worktree.

    Pure standard-library detection (no git binary needed). In a linked worktree
    ``<root>/.git`` is a FILE holding ``gitdir: <main>/.git/worktrees/<name>``; that
    directory has a ``commondir`` file pointing at the main ``.git``. The main root is
    the parent of that common git dir. A normal checkout (``.git`` directory), a
    submodule, a zip download, or any unreadable/odd metadata falls back to ``repo_root``.
    """
    try:
        dot_git = repo_root / ".git"
        if not dot_git.is_file():
            return repo_root
        first = dot_git.read_text(encoding="utf-8").strip().splitlines()[0]
        if not first.startswith("gitdir:"):
            return repo_root
        gitdir = Path(first[len("gitdir:"):].strip())
        if not gitdir.is_absolute():
            gitdir = repo_root / gitdir
        commondir_file = gitdir / "commondir"
        if not commondir_file.is_file():
            return repo_root  # submodule (gitdir without commondir) or unknown layout
        common = Path(commondir_file.read_text(encoding="utf-8").strip())
        if not common.is_absolute():
            common = gitdir / common
        common = common.resolve()
        if common.name != ".git" or not common.is_dir():
            return repo_root  # bare repo or unexpected layout
        return common.parent
    except (OSError, ValueError, IndexError):
        return repo_root


def resolve_dist_roots(repo_root: Path, env: dict | None = None) -> tuple[Path, Path, bool]:
    """Returns ``(dist_dir, archives_dir, redirected)`` for ``repo_root``.

    Precedence: ``OPENHVAC_DIST_DIR`` env var (archives stay beside it), then the main
    worktree (when running in a linked worktree), then ``repo_root`` itself.
    """
    env = os.environ if env is None else env
    override = env.get(DIST_DIR_ENV_VAR, "").strip()
    if override:
        dist = Path(override).expanduser().resolve()
        return dist, dist.parent / "archives", True
    main_root = resolve_main_worktree_root(repo_root)
    return main_root / "dist", main_root / "archives", main_root != repo_root


MAIN_WORKTREE_ROOT = resolve_main_worktree_root(REPO_ROOT)
YAML_ROOT = REPO_ROOT / "yaml"
SERVICES_DIR = YAML_ROOT / "services"
# Artifacts (dist/, archives/) land in the owner's main tree even when built from a
# linked git worktree; the ESPHome working tree (.build/configs) stays per worktree.
DIST_DIR, ARCHIVES_DIR, DIST_REDIRECTED = resolve_dist_roots(REPO_ROOT)
BUILD_DIR = REPO_ROOT / ".build"
CONFIGS_DIR = BUILD_DIR / "configs"
ESPHOME_BUILD_ROOT = CONFIGS_DIR / ".esphome" / "build"
VERSION_FILE = REPO_ROOT / "VERSION"
# All trees share the one Docker volume (openhvac_cache), so the lock and the
# "last action" tracking card live in the main tree's .build/ and serialize builds.
SHARED_BUILD_DIR = MAIN_WORKTREE_ROOT / ".build"
LOCK_FILE = SHARED_BUILD_DIR / "build.lock"
TRACKING_FILE = SHARED_BUILD_DIR / "last_action.json"
CHANNELS_MANIFEST_FILENAME = "channels.json"
CHANNELS_MANIFEST_FILE = DIST_DIR / CHANNELS_MANIFEST_FILENAME
CHANNELS_ROOT_FILE = REPO_ROOT / CHANNELS_MANIFEST_FILENAME
CHANNELS_SCHEMA_VERSION = 1
MAX_STABLE_HISTORY = 5
MAX_PRERELEASE_HISTORY = 10

# -----------------------------------------------------------------------------
# Container & Build Cache Constants
# -----------------------------------------------------------------------------
DEFAULT_DOCKER_IMAGE = "ghcr.io/esphome/esphome"
DEFAULT_ESPHOME_TAG = "2026.10.2"  # pinned: openhvac_core patches ESPHome internals; keep in sync with .github/workflows
CACHE_VOLUME_NAME = "openhvac_cache"

# -----------------------------------------------------------------------------
# Firmware Partition & Memory Constants
# -----------------------------------------------------------------------------
DEFAULT_APP_PARTITION_SIZE = 2031616  # 1.9375 MB (1,984 KB / 0x1F0000) MMU 64KB aligned app partition
DEFAULT_CAL_PARTITION_NAME = "factory_data"

# -----------------------------------------------------------------------------
# Home Assistant Sibling Integration Constants
# -----------------------------------------------------------------------------
HA_DIR_ENV_VAR = "HA_OPENHVAC_DIR"
HA_SIBLING_REPOS = ("ha-openhvac", "ha-linkerlabs")
HA_INTEGRATION_DOMAIN = "linkerlabs"
HA_CUSTOM_COMPONENTS_DIR = "custom_components"
HA_RELEASES_DIR = "releases"

# -----------------------------------------------------------------------------
# Rogue Firmware Test Profiles (Production Bench Testing)
# -----------------------------------------------------------------------------
# Each profile's fields describe what the board does TODAY (strict bootloader rollback while PENDING_VERIFY, managed
# rollback by the probation gates, the Wi-Fi gate at the 300 s ceiling, crash-class unstable counter). The per-case detail
# (console, tokens, events, end state) is in docs/indepth/ota_bench_cases.md R1 to R6.
#   expected_verdict     ABORTED = bootloader rollback on the first reset; INVALID = the image condemns itself (managed
#                        rollback); SAFE_RECOVERY = the image commits, then crashes into Safe Recovery.
#   expected_reset_code  esp_reset_reason_t the SURVIVING image reports: 4 panic, 6 task WDT, 3 software (managed rollback).
#   end_token / expected_reason  the console line that ends the case and its `reason=` (None: no reason field).
#   max_duration_s       from the start of the fault image's first boot to end_token on the console (margin included).
ROGUE_FAULT_PROFILES = {
    "boot_panic": {
        "code": 1,
        "macro": "FAULT_BOOT_PANIC",
        "description": "abort() at the end of setup(), after the history stamp and the boot tokens",
        "expected_verdict": "ABORTED",
        "expected_reset_code": 4,  # ESP_RST_PANIC
        "max_duration_s": 8,
        "end_token": "[OPENHVAC:ROLLBACK]",
        "expected_reason": "reset_during_trial",
        "expected_outcome": "bootloader rolls back on the first reset; previous image boots (reset PANIC) and reports reset_during_trial",
    },
    "twdt_freeze": {
        "code": 2,
        "macro": "FAULT_TWDT_FREEZE",
        "description": "Infinite spin in loop() 10 s after the first loop tick; the 5 s task watchdog panics",
        "expected_verdict": "ABORTED",
        "expected_reset_code": 6,  # ESP_RST_TASK_WDT
        "max_duration_s": 25,
        "end_token": "[OPENHVAC:ROLLBACK]",
        "expected_reason": "reset_during_trial",
        "expected_outcome": "task watchdog reset at about 17 s; bootloader rolls back; previous image boots (reset TASK WATCHDOG) and reports reset_during_trial",
    },
    "dram_starvation": {
        "code": 3,
        "macro": "FAULT_DRAM_STARVATION",
        "description": "Leaks internal DRAM down to about 22 KB (below the 25.6 KB gate) 2 s after the first loop tick",
        "expected_verdict": "INVALID",
        "expected_reset_code": 3,  # ESP_RST_SW: esp_ota_mark_app_invalid_rollback_and_reboot()
        "max_duration_s": 45,
        "end_token": "[OPENHVAC:ROLLBACK]",
        "expected_reason": "dram_starvation",
        "expected_outcome": "gate 3 fails at the first probation evaluation (about 30 s); managed rollback; previous image reports dram_starvation (an OOM abort before 30 s instead gives reset_during_trial)",
    },
    "scheduler_peg": {
        "code": 4,
        "macro": "FAULT_SCHEDULER_PEG",
        "description": "Blocks the loop for 350 ms on every iteration from 2 s after the first loop tick (gate limit 250 ms)",
        "expected_verdict": "INVALID",
        "expected_reset_code": 3,  # ESP_RST_SW: managed rollback
        "max_duration_s": 45,
        "end_token": "[OPENHVAC:ROLLBACK]",
        "expected_reason": "scheduler_starvation",
        "expected_outcome": "gate 2 fails at the first probation evaluation (about 30 s); managed rollback; previous image reports scheduler_starvation",
    },
    "wifi_blackout": {
        "code": 5,
        "macro": "FAULT_WIFI_BLACKOUT",
        "description": "Connection hidden from the probation and a scan that lists the own SSID is injected: the Wi-Fi gate says cannot-associate at the 300 s ceiling",
        "expected_verdict": "INVALID",
        "expected_reset_code": 3,  # ESP_RST_SW: managed rollback
        "max_duration_s": 340,
        "end_token": "[OPENHVAC:ROLLBACK]",
        "expected_reason": "wifi_cannot_associate",
        "expected_outcome": "stays on trial (non-critical) until the 300 s ceiling, then managed rollback with wifi_cannot_associate (about 305 s)",
    },
    "safe_recovery_loop": {
        "code": 6,
        "macro": "FAULT_SAFE_RECOVERY_LOOP",
        "description": "Commits at 30 s, panics at about 34 s, then panics 5 s into each further boot until Safe Recovery (3 unstable boots)",
        "expected_verdict": "SAFE_RECOVERY",
        "expected_reset_code": 4,  # ESP_RST_PANIC
        "max_duration_s": 75,
        "end_token": "[OPENHVAC:RECOVERY] state=entered",
        "expected_reason": None,
        "expected_outcome": "no rollback (the image is committed); 3 crash-class resets enter Safe Recovery on the same slot at about 55 s; the fault is disarmed there; a rescue OTA replaces the image",
    },
}


# -----------------------------------------------------------------------------
# Canonical Path Resolution Helpers
# -----------------------------------------------------------------------------
def get_app_name(brand: str) -> str:
    """Returns canonical normalized ESPHome application name (e.g. 'openhvac-mitsubishi', 'openhvac-hisense-druidblack')."""
    return f"openhvac-{brand.replace('_', '-')}"


def get_brand_build_dir(brand: str) -> Path:
    """Returns the ESPHome root build directory for a given brand."""
    return ESPHOME_BUILD_ROOT / get_app_name(brand)


def get_brand_binary_dir(brand: str) -> Path:
    """Returns the directory containing compiled firmware binaries for a given brand."""
    cand = get_brand_build_dir(brand) / "build"
    # Resilient fallback if nested .esphome directory exists and contains newer build artifacts
    nested = CONFIGS_DIR / ".esphome" / ".esphome" / "build" / get_app_name(brand) / "build"
    if nested.exists():
        if not cand.exists():
            return nested
        cand_time = max((f.stat().st_mtime for f in cand.glob("*.bin")), default=0)
        nested_time = max((f.stat().st_mtime for f in nested.glob("*.bin")), default=0)
        if nested_time > cand_time:
            return nested
    return cand


# -----------------------------------------------------------------------------
# Version & Timing Utilities
# -----------------------------------------------------------------------------
def resolve_firmware_version(brand: str | None = None) -> str:
    """
    Resolves firmware release version for a specific brand or platform baseline:
      1. Brand-scoped Git tag (e.g. 'mitsubishi/v1.2.0' -> '1.2.0').
      2. Global Git tag (e.g. 'v1.0.0' -> '1.0.0').
      3. Brand-specific declared version from yaml/brands/<brand>.yaml (brand_version).
      4. Root ./VERSION file baseline fallback.
      5. Safe ultimate fallback: '1.0.0'.
    """
    tag = get_git_tag(brand)
    if tag:
        clean = tag
        if "/" in clean:
            clean = clean.split("/", 1)[1]
        elif "-" in clean and "-v" in clean:
            clean = clean.split("-v", 1)[1]
        return clean.lstrip("v")

    if brand:
        b_ver = get_brand_version(brand)
        if b_ver:
            return b_ver.lstrip("v")

    if VERSION_FILE.exists():
        content = VERSION_FILE.read_text(encoding="utf-8").strip()
        if content:
            return content.lstrip("v")

    return "1.0.0"


def get_build_timestamp() -> str:
    """Returns compact UTC timestamp: YYYYMMDD-HHMM."""
    return datetime.now(timezone.utc).strftime("%Y%m%d-%H%M")


def format_duration(seconds: float) -> str:
    """Formats elapsed seconds into a readable string (e.g. '1m 24.2s' or '14.2s')."""
    if seconds < 60:
        return f"{seconds:.1f}s"
    minutes = int(seconds // 60)
    rem_seconds = seconds % 60
    return f"{minutes}m {rem_seconds:.1f}s"


__all__ = [
    # Paths & Constants
    "REPO_ROOT",
    "YAML_ROOT",
    "BOARD_DIR",
    "SERVICES_DIR",
    "BRANDS_DIR",
    "EXPERIMENTAL_DIR",
    "DIST_DIR",
    "ARCHIVES_DIR",
    "DIST_REDIRECTED",
    "DIST_DIR_ENV_VAR",
    "MAIN_WORKTREE_ROOT",
    "SHARED_BUILD_DIR",
    "resolve_main_worktree_root",
    "resolve_dist_roots",
    "BUILD_DIR",
    "CONFIGS_DIR",
    "ESPHOME_BUILD_ROOT",
    "VERSION_FILE",
    "LOCK_FILE",
    "TRACKING_FILE",
    "CHANNELS_MANIFEST_FILENAME",
    "CHANNELS_MANIFEST_FILE",
    "CHANNELS_ROOT_FILE",
    "CHANNELS_SCHEMA_VERSION",
    "MAX_STABLE_HISTORY",
    "MAX_PRERELEASE_HISTORY",
    "DEFAULT_DOCKER_IMAGE",
    "DEFAULT_ESPHOME_TAG",
    "CACHE_VOLUME_NAME",
    "DEFAULT_APP_PARTITION_SIZE",
    "DEFAULT_CAL_PARTITION_NAME",
    "DEFAULT_DIAGNOSTIC_PORT",
    "HA_DIR_ENV_VAR",
    "HA_SIBLING_REPOS",
    "HA_INTEGRATION_DOMAIN",
    "HA_CUSTOM_COMPONENTS_DIR",
    "HA_RELEASES_DIR",
    # App Names & Build Dirs
    "get_app_name",
    "get_brand_build_dir",
    "get_brand_binary_dir",
    # Version & Timings
    "resolve_firmware_version",
    "get_build_timestamp",
    "format_duration",
    # Boards (re-exported)
    "get_available_boards",
    "resolve_default_board",
    "load_board_profile",
    "get_partition_offset",
    "get_board_metadata",
    "parse_simple_yaml",
    "parse_yaml_scalar",
    # Brands (re-exported)
    "get_available_brands",
    "get_available_experimental_brands",
    "resolve_brand_file",
    "get_brand_driver_info",
    "get_brand_version",
    "get_brand_display_metadata",
    "set_brand_version",
    # Git Tracker (re-exported)
    "get_all_local_tags",
    "get_git_tag",
    "get_git_commit_hash",
    "is_git_dirty",
    "get_git_branch",
    "sync_build_info_header",
]
