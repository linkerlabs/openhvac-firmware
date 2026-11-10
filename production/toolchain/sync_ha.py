#!/usr/bin/env python3
"""
LinkerLabs Home Assistant Integration Artifact Synchronizer
------------------------------------------------------------
Copies compiled differential .ota.bin binaries and release_manifest.json
from dist/ into the adjacent ha-openhvac repository for local offline
testing and release bundling.
"""

from __future__ import annotations

import json
import os
import shutil
import sys
from pathlib import Path

# Add production root to sys.path
_CURRENT_DIR = Path(__file__).resolve().parent
_PROD_ROOT = _CURRENT_DIR.parent
if str(_PROD_ROOT) not in sys.path:
    sys.path.insert(0, str(_PROD_ROOT))

try:
    from .colors import (
        Colors,
        log_error,
        log_info,
        log_success,
        log_warn,
    )
    from .config import (
        DIST_DIR,
        HA_CUSTOM_COMPONENTS_DIR,
        HA_DIR_ENV_VAR,
        HA_INTEGRATION_DOMAIN,
        HA_RELEASES_DIR,
        HA_SIBLING_REPOS,
        RELEASE_MANIFEST_FILE,
        RELEASE_MANIFEST_FILENAME,
        REPO_ROOT,
        resolve_firmware_version,
    )
except ImportError:
    from toolchain.colors import (
        Colors,
        log_error,
        log_info,
        log_success,
        log_warn,
    )
    from toolchain.config import (
        DIST_DIR,
        HA_CUSTOM_COMPONENTS_DIR,
        HA_DIR_ENV_VAR,
        HA_INTEGRATION_DOMAIN,
        HA_RELEASES_DIR,
        HA_SIBLING_REPOS,
        RELEASE_MANIFEST_FILE,
        RELEASE_MANIFEST_FILENAME,
        REPO_ROOT,
        resolve_firmware_version,
    )


def find_ha_integration_dir() -> Path | None:
    """Locate the adjacent ha-openhvac custom component directory."""
    env_path = os.environ.get(HA_DIR_ENV_VAR)
    if env_path:
        cand = Path(env_path) / HA_CUSTOM_COMPONENTS_DIR / HA_INTEGRATION_DOMAIN
        if cand.exists():
            return cand

    # Check known sibling repositories
    for sibling_name in HA_SIBLING_REPOS:
        sibling = REPO_ROOT.parent / sibling_name / HA_CUSTOM_COMPONENTS_DIR / HA_INTEGRATION_DOMAIN
        if sibling.exists():
            return sibling

    return None


def sync_artifacts_to_ha(
    target_version: str | None = None,
    clean_target: bool = False,
) -> bool:
    """
    Syncs compiled .ota.bin images and release_manifest.json into ha-openhvac.
    
    Target layout:
      ha-openhvac/custom_components/linkerlabs/release_manifest.json
      ha-openhvac/custom_components/linkerlabs/releases/v<version>/
        ├── release_manifest.json
        └── openhvac-<brand>-rev1_0-<version>-<timestamp>.ota.bin
    """
    ha_dir = find_ha_integration_dir()
    if not ha_dir:
        log_warn("ha-openhvac repository not found. Skipping HA sync.")
        return False

    manifest_file = DIST_DIR / RELEASE_MANIFEST_FILENAME
    if not manifest_file.exists():
        log_error(f"Global release manifest not found at {manifest_file}. Run compilation first.")
        return False

    try:
        manifest_data = json.loads(manifest_file.read_text(encoding="utf-8"))
    except Exception as e:
        log_error(f"Failed to parse release manifest: {e}")
        return False

    raw_ver = target_version or resolve_firmware_version()
    clean_ver = raw_ver.lstrip("v")
    version_tag = f"v{clean_ver}"

    target_releases_dir = ha_dir / HA_RELEASES_DIR / version_tag
    target_releases_dir.mkdir(parents=True, exist_ok=True)

    try:
        display_path = str(target_releases_dir.relative_to(REPO_ROOT.parent))
    except ValueError:
        display_path = str(target_releases_dir)

    print(f"\n{Colors.BOLD}{Colors.CYAN}═══════════════════════════════════════════════════════════════{Colors.RESET}")
    print(f"{Colors.BOLD} Syncing OTA Firmware Artifacts to Home Assistant Integration{Colors.RESET}")
    print(f" Target Directory: {display_path}")
    print(f"{Colors.BOLD}{Colors.CYAN}═══════════════════════════════════════════════════════════════{Colors.RESET}\n")

    synced_count = 0
    brands_data = manifest_data.get("brands", {})

    for brand_key, brand_info in sorted(brands_data.items()):
        ota_info = brand_info.get("home_assistant_ota")
        if not ota_info and "boards" in brand_info:
            for b_info in brand_info["boards"].values():
                if isinstance(b_info, dict) and "home_assistant_ota" in b_info:
                    ota_info = b_info["home_assistant_ota"]
                    break
        ota_info = ota_info or {}
        ota_filename = ota_info.get("filename") or ota_info.get("file")
        if not ota_filename:
            continue

        # Look in dist/<brand>/ and dist/
        src_bin = DIST_DIR / brand_key / ota_filename
        if not src_bin.exists():
            src_bin = DIST_DIR / ota_filename

        if src_bin.exists():
            dest_bin = target_releases_dir / ota_filename
            shutil.copy2(src_bin, dest_bin)
            size_kb = dest_bin.stat().st_size / 1024.0
            print(f"  • {Colors.GREEN}{brand_key:<14}{Colors.RESET} : {ota_filename} ({size_kb:.1f} KB)")
            synced_count += 1
        else:
            log_warn(f"OTA binary for brand '{brand_key}' not found at {src_bin}")

    # 1. Copy release_manifest.json into the release version folder
    dest_version_manifest = target_releases_dir / RELEASE_MANIFEST_FILENAME
    shutil.copy2(manifest_file, dest_version_manifest)
    log_info(f"Copied release manifest -> {dest_version_manifest.name}")

    # 2. Copy root release_manifest.json into custom_components/linkerlabs/
    dest_root_manifest = ha_dir / RELEASE_MANIFEST_FILENAME
    shutil.copy2(manifest_file, dest_root_manifest)
    log_info(f"Updated integration root manifest -> {dest_root_manifest.relative_to(ha_dir)}")

    log_success(f"Successfully synced {synced_count} OTA binaries and manifests to Home Assistant ({version_tag})!\n")
    return True


if __name__ == "__main__":
    ver = sys.argv[1] if len(sys.argv) > 1 else None
    success = sync_artifacts_to_ha(target_version=ver)
    sys.exit(0 if success else 1)
