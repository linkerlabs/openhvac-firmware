"""
OpenHVAC Fleet Release Channels Manifest Generator
---------------------------------------------------
Generates the top-level channels.json index for Home Assistant (ha-openhvac).
Decouples release discovery from binary asset storage, enforces the 5-stable +
10-prerelease history window, and emits fast O(1) head pointers.
"""

from __future__ import annotations

import json
import re
import subprocess
from datetime import (
    datetime,
    timezone,
)
from pathlib import Path
from typing import (
    Any,
    Dict,
    List,
    Optional,
    Tuple,
)

import sys

if __package__ is None or __package__ == "":
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
    from toolchain.config import (
        CHANNELS_MANIFEST_FILE,
        CHANNELS_MANIFEST_FILENAME,
        CHANNELS_ROOT_FILE,
        CHANNELS_SCHEMA_VERSION,
        DIST_DIR,
        MAX_PRERELEASE_HISTORY,
        MAX_STABLE_HISTORY,
        REPO_ROOT,
        get_all_local_tags,
        get_available_brands,
        get_brand_display_metadata,
    )
    from toolchain.recipes import (
        RECIPES_DIR,
        load_brand_uart_base,
        validate_recipe_catalog,
    )
else:
    from .config import (
        CHANNELS_MANIFEST_FILE,
        CHANNELS_MANIFEST_FILENAME,
        CHANNELS_ROOT_FILE,
        CHANNELS_SCHEMA_VERSION,
        DIST_DIR,
        MAX_PRERELEASE_HISTORY,
        MAX_STABLE_HISTORY,
        REPO_ROOT,
        get_all_local_tags,
        get_available_brands,
        get_brand_display_metadata,
    )
    from .recipes import (
        RECIPES_DIR,
        load_brand_uart_base,
        validate_recipe_catalog,
    )

GITHUB_REPO_SLUG = "LinkerLabs/openhvac-firmware"
GITHUB_BASE_URL = f"https://github.com/{GITHUB_REPO_SLUG}"


def semver_sort_key(version_str: str) -> Tuple[int, int, int, int, int, int]:
    """
    Parses a SemVer string into a comparable tuple.
    Order: 1.3.0 > 1.3.0-rc.2 > 1.3.0-rc.1 > 1.3.0-beta.1 > 1.3.0-alpha.1 > 1.2.0.
    """
    clean = version_str.strip().lstrip("v")
    prerelease = ""
    if "-" in clean:
        core, prerelease = clean.split("-", 1)
    else:
        core = clean

    parts = []
    for p in core.split("."):
        if p.isdigit():
            parts.append(int(p))
    while len(parts) < 3:
        parts.append(0)

    major, minor, patch = parts[:3]

    # Stable releases rank higher than prereleases of the SAME core version (1 vs 0)
    if not prerelease:
        return (major, minor, patch, 1, 99, 0)

    stage_weight = 0
    num = 0
    m = re.match(r"([a-zA-Z]+)\.?(\d+)?", prerelease)
    if m:
        stage = m.group(1).lower()
        num = int(m.group(2)) if m.group(2) else 0
        if "alpha" in stage:
            stage_weight = 1
        elif "beta" in stage:
            stage_weight = 2
        elif "rc" in stage:
            stage_weight = 3
        else:
            stage_weight = 0

    return (major, minor, patch, 0, stage_weight, num)


def is_prerelease_version(version_str: str) -> bool:
    """Returns True if the version string contains a prerelease indicator."""
    clean = version_str.lstrip("v")
    return "-" in clean or any(kw in clean.lower() for kw in ("alpha", "beta", "rc", "dev"))


def is_valid_release_version(version_str: str) -> bool:
    """
    Returns True if version is a valid, publishable release version.
    The unreleased genesis baseline ('0.0.0') is strictly excluded.
    """
    clean = version_str.strip().lstrip("v")
    if not clean or clean == "0.0.0":
        return False
    return bool(re.match(r"^\d+\.\d+\.\d+(?:-[0-9A-Za-z.-]+)?$", clean))


def parse_tag(tag: str) -> Optional[Tuple[str, str, bool]]:
    """
    Parses a Git tag into (brand, clean_version, is_prerelease).
    Supports formats:
      - mitsubishi/v1.2.0 -> ("mitsubishi", "1.2.0", False)
      - mitsubishi-v1.3.0-rc.1 -> ("mitsubishi", "1.3.0-rc.1", True)
      - v1.0.0 -> (None, "1.0.0", False)
    """
    tag_clean = tag.strip()
    if "/" in tag_clean:
        brand, ver_part = tag_clean.split("/", 1)
        ver = ver_part.lstrip("v")
        return (brand.lower(), ver, is_prerelease_version(ver))

    m = re.match(r"^([a-zA-Z0-9_]+)[-_]v?([0-9]+\.[0-9]+\.[0-9]+(?:-[0-9A-Za-z.-]+)?)$", tag_clean)
    if m:
        brand = m.group(1).lower()
        ver = m.group(2)
        return (brand, ver, is_prerelease_version(ver))

    # Global fleet tag format: v1.0.0
    m_global = re.match(r"^v?([0-9]+\.[0-9]+\.[0-9]+(?:-[0-9A-Za-z.-]+)?)$", tag_clean)
    if m_global:
        ver = m_global.group(1)
        return (None, ver, is_prerelease_version(ver))

    return None




def build_release_entry(
    brand: str,
    version: str,
    tag: str,
    ota_filename: Optional[str] = None,
    sha256: Optional[str] = None,
    size_bytes: Optional[int] = None,
    published_at: Optional[str] = None,
) -> Dict[str, Any]:
    """Constructs a single release descriptor object."""
    filename = ota_filename or f"openhvac-{brand}-{version}.ota.bin"
    is_pre = is_prerelease_version(version)
    tag_ref = tag or f"{brand}/v{version}"

    # Clean download URL for GitHub releases
    download_url = f"{GITHUB_BASE_URL}/releases/download/{tag_ref}/{filename}"
    release_url = f"{GITHUB_BASE_URL}/releases/tag/{tag_ref}"

    entry: Dict[str, Any] = {
        "version": version,
        "channel": "prerelease" if is_pre else "stable",
        "tag": tag_ref,
        "release_url": release_url,
        "ota_url": download_url,
        "sha256": sha256 or "",
        "size_bytes": size_bytes or 0,
        "published_at": published_at or datetime.now(timezone.utc).isoformat(),
    }
    return entry


def generate_channels_manifest(
    output_path: Optional[Path] = None,
    repo_root: Optional[Path] = None,
    extra_brand_manifests: Optional[List[Dict[str, Any]]] = None,
    prune_tags: Optional[Collection[str]] = None,
    recipes_dir: Optional[Path] = None,
) -> Dict[str, Any]:
    """
    Builds the channels.json release index by reconciling:
      1. Existing channels.json catalog as persistent historical truth.
      2. Git tags (<brand>/v* or <brand>-v*) for newly tagged releases.
      3. In-flight release manifests (extra_brand_manifests) from active release workflows.
      4. Local brand distribution manifests (dist/<brand>/manifest.json) for binary hashes.
    Releases are NEVER purged on casual builds or missing local tags; only --sync-git
    with explicit prune_tags may prune orphaned releases deleted on remote.
    """
    available_brands = get_available_brands()
    # Fail fast on any invalid recipe file before touching channels.json
    brand_recipes = validate_recipe_catalog(recipes_dir or RECIPES_DIR, available_brands)
    brand_entries: Dict[str, Dict[str, Dict[str, Any]]] = {b: {} for b in available_brands}

    # 1. Seed existing releases from existing channels.json catalog (Historical Truth)
    seed_paths = []
    if output_path and output_path.exists():
        seed_paths.append(output_path)
    elif CHANNELS_ROOT_FILE.exists():
        seed_paths.append(CHANNELS_ROOT_FILE)

    for catalog_seed_path in seed_paths:
        try:
            seed_data = json.loads(catalog_seed_path.read_text(encoding="utf-8"))
            for b_name, b_data in seed_data.get("brands", {}).items():
                if b_name not in brand_entries:
                    continue
                seed_releases = list(b_data.get("history", []))
                for head_key in ("stable", "prerelease"):
                    head_val = b_data.get(head_key)
                    if isinstance(head_val, dict) and head_val not in seed_releases:
                        seed_releases.append(head_val)

                for rel in seed_releases:
                    r_ver = rel.get("version")
                    if not r_ver or not is_valid_release_version(r_ver):
                        continue
                    # Check if this release was explicitly marked for deletion (pruning)
                    if prune_tags is not None and rel.get("tag") not in prune_tags:
                        continue
                    if r_ver not in brand_entries[b_name]:
                        brand_entries[b_name][r_ver] = dict(rel)
                    else:
                        existing = brand_entries[b_name][r_ver]
                        for field in ("sha256", "size_bytes", "published_at", "ota_url", "release_url"):
                            if not existing.get(field) and rel.get(field):
                                existing[field] = rel[field]
        except Exception:
            pass

    # 2. Harvest additional releases from Git tags
    tags = get_all_local_tags(repo_root)
    for t in tags:
        if prune_tags is not None and t not in prune_tags:
            continue
        parsed = parse_tag(t)
        if not parsed:
            continue
        tag_brand, ver, is_pre = parsed
        if not is_valid_release_version(ver):
            continue

        if tag_brand:
            if tag_brand in brand_entries:
                if ver not in brand_entries[tag_brand]:
                    brand_entries[tag_brand][ver] = build_release_entry(
                        brand=tag_brand,
                        version=ver,
                        tag=t,
                    )
        else:
            # Fleet-wide release tag applies across all brands
            for b in available_brands:
                if ver not in brand_entries[b]:
                    brand_entries[b][ver] = build_release_entry(
                        brand=b,
                        version=ver,
                        tag=t,
                    )

    # 3. Ingest active in-memory pipeline manifests (for active release workflows and test suites)
    if extra_brand_manifests:
        for m in extra_brand_manifests:
            b = m.get("brand")
            ver = m.get("firmware_version")
            if b and ver and b in brand_entries and is_valid_release_version(ver):
                ota_info = m.get("home_assistant_ota") or {}
                tag = f"{b}/v{ver}"
                brand_entries[b][ver] = build_release_entry(
                    brand=b,
                    version=ver,
                    tag=tag,
                    ota_filename=ota_info.get("filename"),
                    sha256=ota_info.get("sha256"),
                    size_bytes=ota_info.get("size_bytes"),
                    published_at=m.get("generated_at"),
                )

    # 4. Augment known releases with local dist/<brand>/manifest.json metadata if available
    for b in available_brands:
        local_manifest_file = DIST_DIR / b / "manifest.json"
        if local_manifest_file.exists():
            try:
                mdata = json.loads(local_manifest_file.read_text(encoding="utf-8"))
                ver = mdata.get("firmware_version")
                # Strict guardrail: Only enrich already recognized releases, NEVER invent phantom unreleased entries!
                if ver and b in brand_entries and ver in brand_entries[b] and is_valid_release_version(ver):
                    ota_info = mdata.get("home_assistant_ota") or {}
                    existing_entry = brand_entries[b][ver]
                    if not existing_entry.get("sha256") and ota_info.get("sha256"):
                        existing_entry["sha256"] = ota_info["sha256"]
                    if not existing_entry.get("size_bytes") and ota_info.get("size_bytes"):
                        existing_entry["size_bytes"] = ota_info["size_bytes"]
                    if ota_info.get("filename"):
                        existing_entry["ota_url"] = f"{GITHUB_BASE_URL}/releases/download/{existing_entry['tag']}/{ota_info['filename']}"
            except Exception:
                pass

    # 5. Construct brand channel views with head pointers and capped sliding windows
    brands_output: Dict[str, Any] = {}

    for b in sorted(available_brands):
        meta = get_brand_display_metadata(b)
        all_releases = list(brand_entries[b].values())

        stables = [r for r in all_releases if not is_prerelease_version(r["version"])]
        prereleases = [r for r in all_releases if is_prerelease_version(r["version"])]

        # Sort strictly by SemVer (newest first)
        stables.sort(key=lambda r: semver_sort_key(r["version"]), reverse=True)
        prereleases.sort(key=lambda r: semver_sort_key(r["version"]), reverse=True)

        # Apply strict sliding window capacity
        curated_stables = stables[:MAX_STABLE_HISTORY]
        curated_prereleases = prereleases[:MAX_PRERELEASE_HISTORY]

        # Fast O(1) head pointers
        stable_head = curated_stables[0] if curated_stables else None
        prerelease_head = curated_prereleases[0] if curated_prereleases else None

        # Merged history pool sorted newest first
        history = sorted(
            curated_stables + curated_prereleases,
            key=lambda r: semver_sort_key(r["version"]),
            reverse=True,
        )

        brands_output[b] = {
            "brand": b,
            "brand_name": meta["brand_name"],
            "display_name": meta["display_name"],
            "protocol_port": meta["protocol_port"],
            "stable": stable_head,
            "prerelease": prerelease_head,
            "history": history,
            "uart": load_brand_uart_base(b),
            "recipes": brand_recipes[b],
        }

    target_paths: List[Path] = []
    if output_path is not None:
        target_paths.append(output_path)
    else:
        target_paths.append(CHANNELS_ROOT_FILE)

    # Preserve generated_at timestamp if catalog content (brands, versions, hashes) is identical
    now_iso = datetime.now(timezone.utc).isoformat()
    for check_p in target_paths:
        if check_p.exists():
            try:
                with open(check_p, "r", encoding="utf-8") as f:
                    existing_doc = json.load(f)
                if (
                    existing_doc.get("schema_version") == CHANNELS_SCHEMA_VERSION
                    and existing_doc.get("brands") == brands_output
                ):
                    now_iso = existing_doc.get("generated_at", now_iso)
                    break
            except Exception:
                pass

    manifest_doc: Dict[str, Any] = {
        "schema_version": CHANNELS_SCHEMA_VERSION,
        "generated_at": now_iso,
        "brands": brands_output,
    }

    manifest_json_str = json.dumps(manifest_doc, indent=2) + "\n"

    for p in target_paths:
        p.parent.mkdir(parents=True, exist_ok=True)
        # Avoid rewriting file if content is identical (preserves file mtime and git status)
        if p.exists():
            try:
                if p.read_text(encoding="utf-8") == manifest_json_str:
                    continue
            except Exception:
                pass
        p.write_text(manifest_json_str, encoding="utf-8")

    return manifest_doc


if __name__ == "__main__":
    doc = generate_channels_manifest()
    print(f"Generated channels.json (Schema v{doc['schema_version']}) for {len(doc['brands'])} brands.")
