"""Unit tests for independent multi-target brand versioning (SemVer, brand versions, composed configs)."""

import sys
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from toolchain.composer import compose_target
from toolchain.config import (
    get_available_brands,
    get_brand_version,
    resolve_firmware_version,
    set_brand_version,
)
from toolchain.semver import (
    bump_version,
    parse_semver,
    semver_key,
)


class TestIndependentBrandVersioning(unittest.TestCase):
    """Brand versioning and SemVer rules of the public toolchain."""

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
        # 1. Starting alpha from stable baseline targets the next patch
        self.assertEqual(bump_version("1.0.0", "alpha"), "1.0.1-alpha.1")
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
        self.assertEqual(bump_version("1.0.1", "alpha"), "1.0.2-alpha.1")

    def test_prerelease_from_stable_targets_next_patch(self):
        """A pre-release of an already released X.Y.Z would sort below it."""
        self.assertEqual(bump_version("1.2.3", "alpha"), "1.2.4-alpha.1")
        self.assertEqual(bump_version("1.2.3", "beta"), "1.2.4-beta.1")
        self.assertEqual(bump_version("1.2.3", "rc"), "1.2.4-rc.1")
        self.assertEqual(bump_version("1.2.3", "prerelease"), "1.2.4-alpha.1")
        # The unreleased genesis baseline keeps seeding the 0.1.0 milestone
        for stage in ("alpha", "beta", "rc"):
            self.assertEqual(bump_version("0.0.0", stage), f"0.1.0-{stage}.1")
        self.assertEqual(bump_version("0.0.0", "prerelease"), "0.1.0-alpha.1")

    def test_prerelease_stage_changes(self):
        """Same stage increments, a higher stage keeps X.Y.Z, a lower stage moves to the next patch."""
        expected = {
            ("0.1.0-alpha.2", "alpha"): "0.1.0-alpha.3",
            ("0.1.0-alpha.2", "beta"): "0.1.0-beta.1",
            ("0.1.0-alpha.2", "rc"): "0.1.0-rc.1",
            ("0.1.0-alpha.2", "prerelease"): "0.1.0-alpha.3",
            ("0.1.0-beta.1", "alpha"): "0.1.1-alpha.1",
            ("0.1.0-beta.1", "beta"): "0.1.0-beta.2",
            ("0.1.0-beta.1", "rc"): "0.1.0-rc.1",
            ("0.1.0-beta.1", "prerelease"): "0.1.0-beta.2",
            ("0.1.0-rc.1", "alpha"): "0.1.1-alpha.1",
            ("0.1.0-rc.1", "beta"): "0.1.1-beta.1",
            ("0.1.0-rc.1", "rc"): "0.1.0-rc.2",
            ("0.1.0-rc.1", "prerelease"): "0.1.0-rc.2",
        }
        for (current, bump), new_version in expected.items():
            with self.subTest(current=current, bump=bump):
                self.assertEqual(bump_version(current, bump), new_version)

    def test_stage_bumps_never_go_backwards(self):
        """Every stage bump yields a strictly higher version than the current one."""
        stage_rank = {"alpha": 0, "beta": 1, "rc": 2}

        def order_key(version):
            major, minor, patch, pre = parse_semver(version)
            if not pre:
                return (major, minor, patch, len(stage_rank), 0)
            stage, number = pre.split(".")
            return (major, minor, patch, stage_rank[stage], int(number))

        for current in ("0.0.0", "1.2.3", "0.1.0-alpha.2", "0.1.0-beta.1", "0.1.0-rc.1", "0.1.0-rc.10"):
            for bump in ("alpha", "beta", "rc", "prerelease"):
                with self.subTest(current=current, bump=bump):
                    self.assertGreater(order_key(bump_version(current, bump)), order_key(current))

    def test_explicit_version_is_unrestricted(self):
        """An explicit version string is taken as given, even if it is lower."""
        self.assertEqual(bump_version("1.2.3", "1.2.3-rc.1"), "1.2.3-rc.1")
        self.assertEqual(bump_version("0.1.0-rc.1", "0.1.0-alpha.1"), "0.1.0-alpha.1")

    def test_brand_display_metadata(self):
        """Verify dynamic extraction of self-describing display names and protocol ports for HA."""
        from toolchain.config import get_brand_display_metadata

        mitsu = get_brand_display_metadata("mitsubishi")
        self.assertEqual(mitsu["brand"], "mitsubishi")
        self.assertEqual(mitsu["brand_name"], "Mitsubishi Electric")

        daikin = get_brand_display_metadata("daikin")
        self.assertEqual(daikin["brand_name"], "Daikin")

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

    def test_semver_order(self):
        order = ["0.1.0-alpha.2", "0.1.0-beta.1", "0.1.0-rc.2", "0.1.0-rc.3", "0.1.0-rc.10", "0.1.0", "0.1.1-alpha.1", "1.0.0"]
        self.assertEqual(sorted(reversed(order), key=semver_key), order)

    def test_the_newer_of_tag_and_declared_version_wins(self):
        """Work after a release must not build images with the version of that release."""
        cases = (
            ("hisense/v0.1.0-rc.2", "0.1.0-rc.3", "0.1.0-rc.3"),  # working towards the next release
            ("hisense/v0.1.0-rc.3", "0.1.0-rc.3", "0.1.0-rc.3"),  # at the release
            ("hisense/v0.1.0", "0.1.0-rc.3", "0.1.0"),  # the declared version was not updated
            ("hisense/v0.1.0-rc.2", None, "0.1.0-rc.2"),
            (None, "0.1.0-rc.3", "0.1.0-rc.3"),
            ("hisense/vnext", "0.1.0-rc.3", "next"),  # not SemVer: the tag wins, as before
        )
        for tag, declared, expected in cases:
            with self.subTest(tag=tag, declared=declared), \
                    patch("toolchain.config.get_git_tag", return_value=tag), \
                    patch("toolchain.config.get_brand_version", return_value=declared):
                self.assertEqual(resolve_firmware_version("hisense"), expected)

    def test_independent_versions_in_composed_config(self):
        """Verify composer embeds the exact brand version into ESPHome substitutions."""
        # Compose Daikin with 1.0.0
        daikin_path = compose_target("daikin", "esp32_4mb", "1.0.0", "20261109-1200")
        daikin_yaml = daikin_path.read_text(encoding="utf-8")
        self.assertIn('firmware_version: "1.0.0"', daikin_yaml)

        # Compose Mitsubishi with 1.2.0 (independent version)
        mitsu_path = compose_target("mitsubishi", "esp32_4mb", "1.2.0", "20261109-1200")
        mitsu_yaml = mitsu_path.read_text(encoding="utf-8")
        self.assertIn('firmware_version: "1.2.0"', mitsu_yaml)

    def test_fleet_wide_major_version_bump(self):
        """Verify fleet-wide major version bump calculations and atomicity."""
        self.assertEqual(bump_version("1.0.0", "major"), "2.0.0")
        self.assertEqual(bump_version("1.4.2", "major"), "2.0.0")
        self.assertEqual(bump_version("1.9.9", "major"), "2.0.0")

        # Verify explicit major version target
        self.assertEqual(bump_version("1.0.0", "2.0.0"), "2.0.0")


if __name__ == "__main__":
    unittest.main()
