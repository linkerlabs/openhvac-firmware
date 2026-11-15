"""Unit tests for independent multi-target brand versioning and manifest merging."""

import sys
from pathlib import Path

_THIS_DIR = Path(__file__).resolve().parent
_PROD = _THIS_DIR.parent if (_THIS_DIR.parent / "toolchain").exists() else _THIS_DIR.parent / "production"
if _PROD.exists() and str(_PROD) not in sys.path:
    sys.path.insert(0, str(_PROD))

import json
import shutil
import tempfile
import unittest
import zipfile

from production.ops.artifacts import (
    create_release_archive,
    ensure_archive_gitignored,
    write_global_release_manifest,
)
from toolchain.composer import compose_target
from toolchain.config import (
    DIST_DIR,
    get_available_brands,
    get_brand_version,
    resolve_firmware_version,
    set_brand_version,
)
from production.ops.release import (
    bump_version,
    parse_semver,
)


class TestIndependentBrandVersioning(unittest.TestCase):
    """Test suite for independent brand versioning, scoped tags, and manifest isolation."""

    def test_parse_and_bump_semver(self):
        """Verify SemVer parser and version bump logic."""
        self.assertEqual(parse_semver("1.0.0"), (1, 0, 0, ""))
        self.assertEqual(parse_semver("v1.2.3-rc1"), (1, 2, 3, "rc1"))
        self.assertEqual(bump_version("1.0.0", "patch"), "1.0.1")
        self.assertEqual(bump_version("1.0.0", "minor"), "1.1.0")
        self.assertEqual(bump_version("1.0.0", "major"), "2.0.0")
        self.assertEqual(bump_version("1.0.0", "1.5.0"), "1.5.0")

    def test_bump_prereleases(self):
        """Verify alpha, beta, rc, and prerelease transitions."""
        # 0. Starting alpha from unreleased 0.0.0 genesis baseline
        self.assertEqual(bump_version("0.0.0", "alpha"), "0.1.0-alpha.1")
        self.assertEqual(bump_version("0.0.0", "minor"), "0.1.0")
        self.assertEqual(bump_version("0.0.0", "patch"), "0.0.1")
        self.assertEqual(bump_version("0.1.0-alpha.1", "alpha"), "0.1.0-alpha.2")
        self.assertEqual(bump_version("0.1.0-alpha.2", "patch"), "0.1.0")
        # 1. Starting alpha from stable baseline
        self.assertEqual(bump_version("1.0.0", "alpha"), "1.0.0-alpha.1")
        # 2. Incrementing consecutive alphas
        self.assertEqual(bump_version("1.0.0-alpha.1", "alpha"), "1.0.0-alpha.2")
        self.assertEqual(bump_version("1.0.0-alpha.2", "prerelease"), "1.0.0-alpha.3")
        # 3. Transitioning from alpha to beta
        self.assertEqual(bump_version("1.0.0-alpha.3", "beta"), "1.0.0-beta.1")
        self.assertEqual(bump_version("1.0.0-beta.1", "beta"), "1.0.0-beta.2")
        # 4. Transitioning to release candidate (rc)
        self.assertEqual(bump_version("1.0.0-beta.2", "rc"), "1.0.0-rc.1")
        self.assertEqual(bump_version("1.0.0-rc.1", "rc"), "1.0.0-rc.2")
        # 5. Finalizing pre-release to stable
        self.assertEqual(bump_version("1.0.0-rc.2", "patch"), "1.0.0")
        self.assertEqual(bump_version("0.1.0-alpha.1", "finalize"), "0.1.0")
        self.assertEqual(bump_version("0.1.0-alpha.1", "stable"), "0.1.0")
        # 6. Milestone shift while in pre-release (prepatch, preminor, premajor)
        self.assertEqual(bump_version("0.1.0-alpha.1", "prepatch"), "0.1.1-alpha.1")
        self.assertEqual(bump_version("0.1.0-alpha.2", "prepatch"), "0.1.1-alpha.1")
        self.assertEqual(bump_version("0.1.0-alpha.1", "preminor"), "0.2.0-alpha.1")
        self.assertEqual(bump_version("0.1.0-alpha.1", "premajor"), "1.0.0-alpha.1")
        self.assertEqual(bump_version("0.1.0-beta.2", "prepatch"), "0.1.1-beta.1")
        # 7. Milestone shift from stable baseline
        self.assertEqual(bump_version("0.1.0", "prepatch"), "0.1.1-alpha.1")
        self.assertEqual(bump_version("0.1.0", "preminor"), "0.2.0-alpha.1")
        self.assertEqual(bump_version("0.1.0", "premajor"), "1.0.0-alpha.1")
        # 8. Next standard patch
        self.assertEqual(bump_version("1.0.0", "patch"), "1.0.1")
        # 9. Next alpha from patch
        self.assertEqual(bump_version("1.0.1", "alpha"), "1.0.1-alpha.1")

    def test_brand_display_metadata(self):
        """Verify dynamic extraction of self-describing display names and protocol ports for HA."""
        from toolchain.config import get_brand_display_metadata

        mitsu = get_brand_display_metadata("mitsubishi")
        self.assertEqual(mitsu["brand"], "mitsubishi")
        self.assertEqual(mitsu["brand_name"], "Mitsubishi Electric")
        self.assertEqual(mitsu["protocol_port"], "CN105")
        self.assertEqual(mitsu["display_name"], "Mitsubishi Electric (CN105)")

        daikin = get_brand_display_metadata("daikin")
        self.assertEqual(daikin["brand_name"], "Daikin")
        self.assertEqual(daikin["protocol_port"], "S21")
        self.assertEqual(daikin["display_name"], "Daikin (S21)")

    def test_all_brands_have_declared_brand_version(self):
        """Verify every production brand declares an explicit brand_version in its YAML."""
        for brand in get_available_brands():
            b_ver = get_brand_version(brand)
            self.assertIsNotNone(
                b_ver,
                f"Brand '{brand}' is missing 'brand_version' declaration in its YAML file!",
            )
            major, minor, patch, _ = parse_semver(b_ver)
            self.assertGreaterEqual(major, 0)

    def test_brand_specific_version_resolution(self):
        """Verify resolve_firmware_version returns the brand-specific version."""
        for brand in get_available_brands():
            resolved = resolve_firmware_version(brand)
            b_ver = get_brand_version(brand)
            self.assertEqual(resolved, b_ver)

    def test_independent_versions_in_composed_config(self):
        """Verify composer embeds the exact brand version into ESPHome substitutions."""
        # Compose Daikin with 1.0.0
        daikin_path = compose_target("daikin", "rev1_0", "1.0.0", "20261109-1200")
        daikin_yaml = daikin_path.read_text(encoding="utf-8")
        self.assertIn('firmware_version: "1.0.0"', daikin_yaml)

        # Compose Mitsubishi with 1.2.0 (independent version)
        mitsu_path = compose_target("mitsubishi", "rev1_0", "1.2.0", "20261109-1200")
        mitsu_yaml = mitsu_path.read_text(encoding="utf-8")
        self.assertIn('firmware_version: "1.2.0"', mitsu_yaml)

    def test_manifest_non_destructive_merging(self):
        """
        Critical OTA guardrail: Releasing/building a single brand (e.g. Mitsubishi)
        must NOT wipe out other brands (e.g. Hisense) from dist/release_manifest.json!
        """
        temp_dir = Path(tempfile.mkdtemp(prefix="openhvac_manifest_test_"))
        try:
            manifest_file = temp_dir / "release_manifest.json"

            # 1. Simulate existing release with Hisense at 1.0.0
            existing_data = {
                "generated_at": "2026-09-01T10:00:00Z",
                "brands": {
                    "hisense": {
                        "brand": "hisense",
                        "firmware_version": "1.0.0",
                        "home_assistant_ota": {
                            "filename": "openhvac-hisense-1.0.0.ota.bin",
                            "sha256": "hisense_ota_sha",
                            "size_bytes": 800,
                        },
                        "jig_provisioning": {
                            "flash_layout": [
                                {
                                    "name": "base_firmware",
                                    "filename": "openhvac-hisense-1.0.0.factory.bin",
                                    "flash_offset": "0x0",
                                    "sha256": "hisense_factory_sha",
                                    "size_bytes": 1000,
                                },
                            ],
                        },
                    }
                },
            }
            manifest_file.write_text(json.dumps(existing_data, indent=2), encoding="utf-8")

            # 2. Mock DIST_DIR temporarily to test write_global_release_manifest
            import production.ops.artifacts as artifacts_mod
            orig_dist = artifacts_mod.DIST_DIR
            artifacts_mod.DIST_DIR = temp_dir

            try:
                # 3. Simulate building only Mitsubishi at 1.2.0
                mitsu_manifest = {
                    "brand": "mitsubishi",
                    "firmware_version": "1.2.0",
                    "home_assistant_ota": {
                        "filename": "openhvac-mitsubishi-1.2.0.ota.bin",
                        "sha256": "mitsu_ota_sha",
                        "size_bytes": 900,
                    },
                    "jig_provisioning": {
                        "flash_layout": [
                            {
                                "name": "base_firmware",
                                "filename": "openhvac-mitsubishi-1.2.0.factory.bin",
                                "flash_offset": "0x0",
                                "sha256": "mitsu_factory_sha",
                                "size_bytes": 1100,
                            },
                        ],
                    },
                }

                write_global_release_manifest([mitsu_manifest])

                # 4. Read back the merged manifest
                updated = json.loads(manifest_file.read_text(encoding="utf-8"))
                brands = updated.get("brands", {})

                # Both brands must be present!
                self.assertIn("hisense", brands)
                self.assertIn("mitsubishi", brands)

                # Hisense remained intact at 1.0.0
                self.assertEqual(brands["hisense"]["firmware_version"], "1.0.0")
                # Mitsubishi updated to 1.2.0
                self.assertEqual(brands["mitsubishi"]["firmware_version"], "1.2.0")

            finally:
                artifacts_mod.DIST_DIR = orig_dist

        finally:
            shutil.rmtree(temp_dir, ignore_errors=True)

    def test_manifest_and_channels_merging(self):
        """Verify that building different brands non-destructively merges into release_manifest and channels."""
        temp_dir = Path(tempfile.mkdtemp())
        try:
            import production.ops.artifacts as artifacts_mod
            orig_dist = artifacts_mod.DIST_DIR
            artifacts_mod.DIST_DIR = temp_dir

            try:
                # 1. First build Mitsubishi at 1.2.0
                mitsu_manifest = {
                    "brand": "mitsubishi",
                    "firmware_version": "1.2.0",
                    "home_assistant_ota": {
                        "filename": "openhvac-mitsubishi-1.2.0.ota.bin",
                        "size_bytes": 900,
                        "sha256": "mitsu_sha",
                    },
                    "jig_provisioning": {
                        "flash_layout": [
                            {
                                "name": "base_firmware",
                                "filename": "openhvac-mitsubishi-1.2.0.factory.bin",
                                "flash_offset": "0x0",
                                "size_bytes": 1100,
                                "sha256": "f_mitsu_sha",
                            },
                        ],
                    },
                }
                write_global_release_manifest([mitsu_manifest])

                # 2. Next build Daikin at 1.0.4
                daikin_manifest = {
                    "brand": "daikin",
                    "firmware_version": "1.0.4",
                    "home_assistant_ota": {
                        "filename": "openhvac-daikin-1.0.4.ota.bin",
                        "size_bytes": 850,
                        "sha256": "daikin_sha",
                    },
                    "jig_provisioning": {
                        "flash_layout": [
                            {
                                "name": "base_firmware",
                                "filename": "openhvac-daikin-1.0.4.factory.bin",
                                "flash_offset": "0x0",
                                "size_bytes": 1050,
                                "sha256": "f_daikin_sha",
                            },
                        ],
                    },
                }
                write_global_release_manifest([daikin_manifest])

                # 3. Read back and verify both brands are preserved in the release manifest!
                manifest_file = temp_dir / "release_manifest.json"
                updated = json.loads(manifest_file.read_text(encoding="utf-8"))
                brands = updated["brands"]
                self.assertIn("mitsubishi", brands)
                self.assertIn("daikin", brands)
                self.assertEqual(brands["mitsubishi"]["firmware_version"], "1.2.0")
                self.assertEqual(brands["daikin"]["firmware_version"], "1.0.4")
                self.assertIn("version", updated)

                # 4. Verify channels.json was automatically generated with schema_version: 1
                channels_file = temp_dir / "channels.json"
                self.assertTrue(channels_file.exists())
                channels_data = json.loads(channels_file.read_text(encoding="utf-8"))
                self.assertEqual(channels_data["schema_version"], 1)
                self.assertIn("mitsubishi", channels_data["brands"])
                self.assertIn("daikin", channels_data["brands"])

            finally:
                artifacts_mod.DIST_DIR = orig_dist

        finally:
            shutil.rmtree(temp_dir, ignore_errors=True)

    def test_fleet_wide_major_version_bump(self):
        """Verify fleet-wide major version bump calculations and atomicity."""
        self.assertEqual(bump_version("1.0.0", "major"), "2.0.0")
        self.assertEqual(bump_version("1.4.2", "major"), "2.0.0")
        self.assertEqual(bump_version("1.9.9", "major"), "2.0.0")

        # Verify explicit major version target
        self.assertEqual(bump_version("1.0.0", "2.0.0"), "2.0.0")

    def test_release_archive_creation_and_compression(self):
        """Verify local release archive creation and zip compression for single-brand release."""
        temp_dir = tempfile.mkdtemp()
        try:
            temp_dist = Path(temp_dir) / "dist"
            temp_archives = Path(temp_dir) / "archives"
            temp_dist.mkdir(parents=True)
            temp_archives.mkdir(parents=True)

            brand_dist = temp_dist / "mitsubishi"
            brand_dist.mkdir(parents=True)
            (brand_dist / "openhvac-mitsubishi-rev1_0-1.2.3.factory.bin").write_bytes(b"FACTORY_MOCK_DATA" * 50)
            (brand_dist / "openhvac-mitsubishi-rev1_0-1.2.3.ota.bin").write_bytes(b"OTA_MOCK_DATA" * 50)
            (brand_dist / "manifest.json").write_text('{"brand": "mitsubishi"}', encoding="utf-8")
            (temp_dist / "release_manifest.json").write_text('{"release_version": "1.2.3"}', encoding="utf-8")

            import production.ops.artifacts as artifacts_mod
            orig_dist = artifacts_mod.DIST_DIR
            artifacts_mod.DIST_DIR = temp_dist
            try:
                archive_path = create_release_archive(
                    version="1.2.3",
                    brand="mitsubishi",
                    board="rev1_0",
                    output_dir=temp_archives,
                )

                self.assertTrue(archive_path.exists())
                self.assertEqual(archive_path.name, "openhvac-mitsubishi-v1.2.3.zip")
                self.assertTrue(zipfile.is_zipfile(archive_path))

                with zipfile.ZipFile(archive_path, "r") as zf:
                    namelist = zf.namelist()
                    self.assertIn("mitsubishi/openhvac-mitsubishi-rev1_0-1.2.3.factory.bin", namelist)
                    self.assertIn("mitsubishi/openhvac-mitsubishi-rev1_0-1.2.3.ota.bin", namelist)
                    self.assertIn("mitsubishi/manifest.json", namelist)
                    self.assertIn("release_manifest.json", namelist)

                    # Verify compression ratio (compressed size should be smaller than uncompressed)
                    info = zf.getinfo("mitsubishi/openhvac-mitsubishi-rev1_0-1.2.3.factory.bin")
                    self.assertEqual(info.compress_type, zipfile.ZIP_DEFLATED)
                    self.assertLess(info.compress_size, info.file_size)
            finally:
                artifacts_mod.DIST_DIR = orig_dist
        finally:
            shutil.rmtree(temp_dir, ignore_errors=True)

    def test_release_archive_fleet_creation(self):
        """Verify local fleet-wide release archive creation and zip compression."""
        temp_dir = tempfile.mkdtemp()
        try:
            temp_dist = Path(temp_dir) / "dist"
            temp_archives = Path(temp_dir) / "archives"
            temp_dist.mkdir(parents=True)
            temp_archives.mkdir(parents=True)

            for b in ("mitsubishi", "daikin"):
                b_dir = temp_dist / b
                b_dir.mkdir(parents=True)
                (b_dir / f"openhvac-{b}-rev1_0-2.0.0.ota.bin").write_bytes(b"OTA_BINARY" * 40)
                (b_dir / "manifest.json").write_text(f'{{"brand": "{b}"}}', encoding="utf-8")
            (temp_dist / "release_manifest.json").write_text('{"fleet": true}', encoding="utf-8")

            import production.ops.artifacts as artifacts_mod
            orig_dist = artifacts_mod.DIST_DIR
            artifacts_mod.DIST_DIR = temp_dist
            try:
                archive_path = create_release_archive(
                    version="2.0.0",
                    brand="all",
                    output_dir=temp_archives,
                )

                self.assertTrue(archive_path.exists())
                self.assertEqual(archive_path.name, "openhvac-fleet-v2.0.0.zip")
                self.assertTrue(zipfile.is_zipfile(archive_path))

                with zipfile.ZipFile(archive_path, "r") as zf:
                    namelist = zf.namelist()
                    self.assertIn("mitsubishi/openhvac-mitsubishi-rev1_0-2.0.0.ota.bin", namelist)
                    self.assertIn("daikin/openhvac-daikin-rev1_0-2.0.0.ota.bin", namelist)
                    self.assertIn("release_manifest.json", namelist)
            finally:
                artifacts_mod.DIST_DIR = orig_dist
        finally:
            shutil.rmtree(temp_dir, ignore_errors=True)

    def test_ensure_archive_gitignored(self):
        """Verify ensure_archive_gitignored idempotently adds archives/ and zip patterns to .gitignore."""
        temp_dir = tempfile.mkdtemp()
        try:
            git_ignore = Path(temp_dir) / ".gitignore"
            git_ignore.write_text(".build/\ndist/\n", encoding="utf-8")

            ensure_archive_gitignored(Path(temp_dir))
            content = git_ignore.read_text(encoding="utf-8")
            self.assertIn("archives/", content)
            self.assertIn("*.zip", content)
            self.assertIn("*.tar.gz", content)

            # Re-running must be idempotent and not duplicate
            ensure_archive_gitignored(Path(temp_dir))
            content_after = git_ignore.read_text(encoding="utf-8")
            self.assertEqual(content.count("archives/"), 1)
            self.assertEqual(content_after.count("archives/"), 1)
        finally:
            shutil.rmtree(temp_dir, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
