"""Unified artifact staging and management for OpenHVAC firmware builds."""

from __future__ import annotations

import shutil
from pathlib import Path
from typing import NamedTuple

from .binary_inspector import (
    verify_descriptor_identity,
    verify_fixed_offset_descriptor,
)
from .build_guards import run_output_guards
from .config import (
    DIST_DIR,
    get_app_name,
    get_brand_binary_dir,
)


class StagedArtifacts(NamedTuple):
    brand: str
    board: str
    version: str
    brand_dist: Path
    factory_bin: Path
    ota_bin: Path


def stage_brand_artifacts(brand: str, board: str, version: str, output_dir: Path | None = None) -> StagedArtifacts:
    """
    Finds compiled binaries for a brand/board and stages them into <output_dir>/<brand>/
    with fully qualified, self-describing names.
    Shared by both build.py (DIY developer CLI, diy/) and production pipelines (the default, dist/).
    """
    brand_dist = (output_dir or DIST_DIR) / brand
    brand_dist.mkdir(parents=True, exist_ok=True)

    binary_dir = get_brand_binary_dir(brand)
    app_name = get_app_name(brand)

    # Locate compiled factory and OTA binaries (supports standard, project-named, and ESPHome aliases)
    factory_candidates = [
        binary_dir / "firmware.factory.bin",
        binary_dir / f"{app_name}.factory.bin",
        binary_dir / "openhvac.factory.bin",
    ]
    ota_candidates = [
        binary_dir / "firmware.ota.bin",
        binary_dir / f"{app_name}.bin",
        binary_dir / "openhvac.bin",
    ]

    factory_src = max((c for c in factory_candidates if c.exists()), key=lambda p: p.stat().st_mtime, default=None)
    ota_src = max((c for c in ota_candidates if c.exists()), key=lambda p: p.stat().st_mtime, default=None)

    if not factory_src or not ota_src:
        raise FileNotFoundError(f"Could not locate compiled binaries for '{brand}' in {binary_dir}")

    # Guard: the device accepts an OTA image only if it carries the OpenHVAC descriptor at its fixed offset.
    # Fail the build here rather than ship an image that every device would reject.
    verify_fixed_offset_descriptor(ota_src)
    verify_descriptor_identity(ota_src, brand, version)

    # Guard: rollback, task-WDT panic, no downgrade protection, and the NVS partition must be as shipped devices expect.
    run_output_guards(brand)

    # Clean previous binary artifacts for this brand to keep dist/<brand>/ neat
    for old_bin in brand_dist.glob("*.bin"):
        try:
            old_bin.unlink()
        except Exception:
            pass

    factory_name = f"openhvac-{brand}-{version}.factory.bin"
    ota_name = f"openhvac-{brand}-{version}.ota.bin"

    factory_dest = brand_dist / factory_name
    ota_dest = brand_dist / ota_name

    shutil.copy2(factory_src, factory_dest)
    shutil.copy2(ota_src, ota_dest)

    return StagedArtifacts(
        brand=brand,
        board=board,
        version=version,
        brand_dist=brand_dist,
        factory_bin=factory_dest,
        ota_bin=ota_dest,
    )
