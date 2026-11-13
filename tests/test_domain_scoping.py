"""Unit tests for domain-scoped modules: SemVer, Binary Splicer, and GitHub Client."""

import re
import shutil
import tempfile
import unittest
from pathlib import Path

from toolchain.semver import (
    bump_version,
    parse_semver,
)
from production.ops.binary_splicer import (
    enforce_partition_safety,
    resolve_cal_offset,
    splice_factory_data,
)
from production.ops.github_client import (
    get_github_auth_token,
    get_github_repo_slug,
)


class TestDomainScoping(unittest.TestCase):
    """Verifies domain isolation, clean interfaces, and edge-case behavior."""

    # 1. SemVer Domain
    def test_parse_semver_valid(self):
        self.assertEqual(parse_semver("1.0.0"), (1, 0, 0, ""))
        self.assertEqual(parse_semver("v2.1.3-alpha.4"), (2, 1, 3, "alpha.4"))
        self.assertEqual(parse_semver("0.0.1-rc.1"), (0, 0, 1, "rc.1"))

    def test_parse_semver_invalid_raises_value_error(self):
        with self.assertRaises(ValueError):
            parse_semver("invalid-version")
        with self.assertRaises(ValueError):
            parse_semver("1.0")

    def test_bump_version_transitions(self):
        self.assertEqual(bump_version("1.0.0", "patch"), "1.0.1")
        self.assertEqual(bump_version("1.0.1-alpha.1", "alpha"), "1.0.1-alpha.2")
        self.assertEqual(bump_version("1.0.1-alpha.2", "finalize"), "1.0.1")
        self.assertEqual(bump_version("1.0.1", "minor"), "1.1.0")
        self.assertEqual(bump_version("1.1.0", "major"), "2.0.0")

    # 2. Binary Splicer Domain
    def test_resolve_cal_offset(self):
        offset_str, offset_int = resolve_cal_offset("rev1_0")
        self.assertEqual(offset_str, "0x3FF000")
        self.assertEqual(offset_int, 0x3FF000)
        self.assertEqual(offset_int, 4190208)

    def test_splice_factory_data(self):
        temp_dir = tempfile.mkdtemp()
        try:
            factory_bin = Path(temp_dir) / "factory.bin"
            sector_bin = Path(temp_dir) / "factory_data.bin"

            # Create 128 KB mock factory binary
            factory_data = bytearray([0xAA] * (128 * 1024))
            factory_bin.write_bytes(factory_data)

            # Create 4 KB mock factory data payload
            sector_data = b"MOCK_FACTORY_DATA_PAYLOAD_AT_OFFSET" * 100
            sector_bin.write_bytes(sector_data)

            offset = 0xF000
            success = splice_factory_data(factory_bin, sector_bin, offset)
            self.assertTrue(success)

            # Read back spliced factory binary and verify byte-exact placement
            spliced_data = factory_bin.read_bytes()
            self.assertEqual(spliced_data[offset : offset + len(sector_data)], sector_data)
            # Verify prefix is intact
            self.assertEqual(spliced_data[:offset], bytes([0xAA] * offset))
        finally:
            shutil.rmtree(temp_dir, ignore_errors=True)

    def test_splice_factory_data_missing_files_returns_false(self):
        non_existent = Path("non_existent_path_xyz.bin")
        self.assertFalse(splice_factory_data(non_existent, non_existent, 0xF000))

    # 3. GitHub Client Domain
    def test_github_repo_slug_regex(self):
        urls = [
            ("https://github.com/linkerlabs/openhvac-firmware.git", ("linkerlabs", "openhvac-firmware")),
            ("https://github.com/linkerlabs/openhvac-firmware", ("linkerlabs", "openhvac-firmware")),
            ("git@github.com:linkerlabs/openhvac-firmware.git", ("linkerlabs", "openhvac-firmware")),
        ]
        pattern = r"github\.com[:/]([^/]+)/([^/]+?)(?:\.git)?$"
        for url, expected in urls:
            match = re.search(pattern, url)
            self.assertIsNotNone(match)
            self.assertEqual((match.group(1), match.group(2)), expected)


if __name__ == "__main__":
    unittest.main()
