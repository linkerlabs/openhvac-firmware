"""Unit tests for toolchain/channels.py fleet release index generator."""

import json
import shutil
import tempfile
import unittest
from pathlib import Path

from toolchain.channels import (
    build_release_entry,
    generate_channels_manifest,
    is_prerelease_version,
    parse_tag,
    semver_sort_key,
)
from toolchain.config import (
    CHANNELS_SCHEMA_VERSION,
    MAX_PRERELEASE_HISTORY,
    MAX_STABLE_HISTORY,
)


class TestChannelsManifest(unittest.TestCase):
    """Test suite for channels.json index generation, SemVer sorting, and capacity rules."""

    def test_semver_sort_key(self):
        """Verify strict SemVer 2.0.0 comparator ordering across stable and prerelease stages."""
        versions = [
            "1.0.0",
            "1.1.0",
            "1.2.0",
            "1.3.0-alpha.1",
            "1.3.0-beta.1",
            "1.3.0-beta.2",
            "1.3.0-rc.1",
            "1.3.0-rc.2",
            "1.3.0",
            "2.0.0-alpha.1",
        ]
        sorted_asc = sorted(versions, key=semver_sort_key)
        expected = [
            "1.0.0",
            "1.1.0",
            "1.2.0",
            "1.3.0-alpha.1",
            "1.3.0-beta.1",
            "1.3.0-beta.2",
            "1.3.0-rc.1",
            "1.3.0-rc.2",
            "1.3.0",
            "2.0.0-alpha.1",
        ]
        self.assertEqual(sorted_asc, expected)

        # Reverse sort (newest first)
        sorted_desc = sorted(versions, key=semver_sort_key, reverse=True)
        self.assertEqual(sorted_desc[0], "2.0.0-alpha.1")
        self.assertEqual(sorted_desc[1], "1.3.0")
        self.assertEqual(sorted_desc[2], "1.3.0-rc.2")
        self.assertEqual(sorted_desc[-1], "1.0.0")

    def test_is_prerelease_version(self):
        """Verify prerelease identification."""
        self.assertFalse(is_prerelease_version("1.0.0"))
        self.assertFalse(is_prerelease_version("v2.1.4"))
        self.assertTrue(is_prerelease_version("1.0.0-alpha.1"))
        self.assertTrue(is_prerelease_version("1.0.0-beta.3"))
        self.assertTrue(is_prerelease_version("1.0.0-rc.2"))
        self.assertTrue(is_prerelease_version("0.1.0-dev"))

    def test_parse_tag(self):
        """Verify parsing of various Git tag naming conventions."""
        self.assertEqual(parse_tag("mitsubishi/v1.2.0"), ("mitsubishi", "1.2.0", False))
        self.assertEqual(parse_tag("mitsubishi-v1.3.0-rc.1"), ("mitsubishi", "1.3.0-rc.1", True))
        self.assertEqual(parse_tag("daikin/v0.1.0-alpha.5"), ("daikin", "0.1.0-alpha.5", True))
        self.assertEqual(parse_tag("v1.5.0"), (None, "1.5.0", False))
        self.assertIsNone(parse_tag("unrelated-tag"))

    def test_build_release_entry(self):
        """Verify structure of single release descriptor."""
        entry = build_release_entry(
            brand="mitsubishi",
            version="1.2.0",
            tag="mitsubishi/v1.2.0",
            ota_filename="openhvac-mitsubishi-1.2.0.ota.bin",
            sha256="abcdef123456",
            size_bytes=1000000,
        )
        self.assertEqual(entry["version"], "1.2.0")
        self.assertEqual(entry["channel"], "stable")
        self.assertEqual(entry["sha256"], "abcdef123456")
        self.assertEqual(entry["size_bytes"], 1000000)
        self.assertIn("download", entry["ota_url"])

    def test_channels_sliding_window_capacity_capping(self):
        """
        Verify that channels strictly enforces max 5 stable releases
        and max 10 prereleases in the history window.
        """
        temp_dir = Path(tempfile.mkdtemp())
        try:
            output_file = temp_dir / "channels.json"

            # Create synthetic brand manifests: 8 stable releases + 14 prereleases
            stables = [f"1.{i}.0" for i in range(8)]  # 1.0.0 through 1.7.0
            prereleases = [f"2.0.0-rc.{i}" for i in range(1, 15)]  # 2.0.0-rc.1 through rc.14

            extra_manifests = []
            for s in stables:
                extra_manifests.append({
                    "brand": "mitsubishi",
                    "firmware_version": s,
                    "home_assistant_ota": {
                        "filename": f"openhvac-mitsubishi-{s}.ota.bin",
                        "sha256": f"sha_stable_{s}",
                        "size_bytes": 1000000,
                    },
                })
            for p in prereleases:
                extra_manifests.append({
                    "brand": "mitsubishi",
                    "firmware_version": p,
                    "home_assistant_ota": {
                        "filename": f"openhvac-mitsubishi-{p}.ota.bin",
                        "sha256": f"sha_pre_{p}",
                        "size_bytes": 1010000,
                    },
                })

            manifest = generate_channels_manifest(
                output_path=output_file,
                extra_brand_manifests=extra_manifests,
            )

            self.assertEqual(manifest["schema_version"], CHANNELS_SCHEMA_VERSION)
            self.assertIn("brands", manifest)
            mitsu = manifest["brands"]["mitsubishi"]

            # Head pointers
            self.assertIsNotNone(mitsu["stable"])
            self.assertEqual(mitsu["stable"]["version"], "1.7.0")  # Newest stable
            self.assertIsNotNone(mitsu["prerelease"])
            self.assertEqual(mitsu["prerelease"]["version"], "2.0.0-rc.14")  # Newest prerelease

            # History list checks
            history = mitsu["history"]
            hist_stables = [r for r in history if r["channel"] == "stable"]
            hist_prereleases = [r for r in history if r["channel"] == "prerelease"]

            self.assertEqual(len(hist_stables), MAX_STABLE_HISTORY)  # Max 5
            self.assertEqual(len(hist_prereleases), MAX_PRERELEASE_HISTORY)  # Max 10
            self.assertEqual(len(history), MAX_STABLE_HISTORY + MAX_PRERELEASE_HISTORY)  # 15 total

            # Check that history is sorted strictly newest first
            versions_in_hist = [r["version"] for r in history]
            expected_sorted = sorted(versions_in_hist, key=semver_sort_key, reverse=True)
            self.assertEqual(versions_in_hist, expected_sorted)

        finally:
            shutil.rmtree(temp_dir, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
