"""Unit tests for remote Git & tag synchronizer and guard rail."""

from __future__ import annotations

import sys
from pathlib import Path

_REPO_ROOT = Path(__file__).resolve().parent.parent
if str(_REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(_REPO_ROOT))

import unittest
from unittest.mock import (
    MagicMock,
    patch,
)

from production.ops.git_sync import (
    check_git_guard_rail,
    get_all_local_tags,
    reconcile_brand_versions,
    sync_git_repository,
)


class TestGitSync(unittest.TestCase):
    """Test suite for git synchronizer and safety guard rails."""

    def test_guard_rail_returns_tuple(self):
        """Verify check_git_guard_rail returns expected tuple type."""
        is_clean, dirty_files = check_git_guard_rail()
        self.assertIsInstance(is_clean, bool)
        self.assertIsInstance(dirty_files, list)

    def test_get_all_local_tags_returns_list(self):
        """Verify get_all_local_tags returns a list of strings."""
        tags = get_all_local_tags()
        self.assertIsInstance(tags, list)
        for t in tags:
            self.assertIsInstance(t, str)

    @patch("production.ops.git_sync.check_git_guard_rail")
    def test_sync_aborts_when_guard_rail_fails(self, mock_guard):
        """Ensure sync_git_repository immediately aborts when working tree is dirty."""
        mock_guard.return_value = (False, ["M yaml/brands/mitsubishi.yaml"])
        result = sync_git_repository(remote="origin")
        self.assertFalse(result)

    @patch("production.ops.git_sync.check_git_guard_rail")
    @patch("production.ops.git_sync.subprocess.run")
    @patch("toolchain.channels.generate_channels_manifest")
    def test_sync_runs_fetch_when_clean(self, mock_gen_channels, mock_subproc, mock_guard):
        """Ensure git fetch --prune --prune-tags is called when working tree is clean."""
        mock_guard.return_value = (True, [])
        mock_proc = MagicMock()
        mock_proc.returncode = 0
        mock_proc.stdout = ""
        mock_proc.stderr = ""
        mock_subproc.return_value = mock_proc

        result = sync_git_repository(remote="origin")
        self.assertTrue(result)
        # Check that fetch --prune --prune-tags was invoked
        called_cmds = [call.args[0] for call in mock_subproc.call_args_list if call.args]
        fetch_called = any(
            cmd[:4] == ["git", "fetch", "--prune", "--prune-tags"]
            for cmd in called_cmds
            if isinstance(cmd, list)
        )
        self.assertTrue(fetch_called, "git fetch --prune --prune-tags was not called")
        self.assertTrue(mock_gen_channels.called, "generate_channels_manifest was not called")

    @patch("toolchain.brands.set_brand_version")
    @patch("toolchain.brands.get_brand_version")
    @patch("toolchain.brands.get_available_brands")
    @patch("toolchain.brands.get_available_experimental_brands")
    def test_reconcile_brand_versions_rolls_back_when_release_deleted(
        self, mock_exp_brands, mock_avail_brands, mock_get_ver, mock_set_ver
    ):
        """Ensure reconcile_brand_versions rolls back brand version to match highest remaining tag."""
        mock_avail_brands.return_value = ["mitsubishi", "daikin"]
        mock_exp_brands.return_value = []
        mock_get_ver.side_effect = lambda b: "0.1.0-alpha.2" if b == "mitsubishi" else "0.0.0"

        # Simulating that mitsubishi/v0.1.0-alpha.2 was deleted, so only alpha.1 remains
        active_tags = ["mitsubishi/v0.1.0-alpha.1"]
        pruned_tags = {"mitsubishi/v0.1.0-alpha.2"}
        rolled_brands, rolled_fleet = reconcile_brand_versions(
            active_tags=active_tags,
            pruned_tags=pruned_tags,
        )

        self.assertIn("mitsubishi", rolled_brands)
        self.assertEqual(rolled_brands["mitsubishi"], ("0.1.0-alpha.2", "0.1.0-alpha.1"))
        mock_set_ver.assert_called_with("mitsubishi", "0.1.0-alpha.1")

    @patch("toolchain.brands.set_brand_version")
    @patch("toolchain.brands.get_brand_version")
    @patch("toolchain.brands.get_available_brands")
    @patch("toolchain.brands.get_available_experimental_brands")
    def test_reconcile_brand_versions_rolls_back_to_genesis_when_all_tags_deleted(
        self, mock_exp_brands, mock_avail_brands, mock_get_ver, mock_set_ver
    ):
        """Ensure reconcile_brand_versions rolls back to '0.0.0' when all brand tags are deleted."""
        mock_avail_brands.return_value = ["mitsubishi"]
        mock_exp_brands.return_value = []
        mock_get_ver.return_value = "0.1.0-alpha.1"

        # No active tags remaining, but tag was pruned
        active_tags = []
        pruned_tags = {"mitsubishi/v0.1.0-alpha.1"}
        rolled_brands, rolled_fleet = reconcile_brand_versions(
            active_tags=active_tags,
            pruned_tags=pruned_tags,
        )

        self.assertIn("mitsubishi", rolled_brands)
        self.assertEqual(rolled_brands["mitsubishi"], ("0.1.0-alpha.1", "0.0.0"))
        mock_set_ver.assert_called_with("mitsubishi", "0.0.0")

    @patch("toolchain.config.VERSION_FILE")
    @patch("toolchain.brands.set_brand_version")
    @patch("toolchain.brands.get_brand_version")
    @patch("toolchain.brands.get_available_brands")
    @patch("toolchain.brands.get_available_experimental_brands")
    def test_reconcile_major_all_release_rollback_affects_all_brands(
        self, mock_exp, mock_avail, mock_get_ver, mock_set_ver, mock_version_file
    ):
        """
        Verify that deleting a major fleet-wide release (v2.0.0) automatically rolls back
        ALL brands and ./VERSION to the previous fleet tag (v1.0.0).
        """
        mock_version_file.exists.return_value = True
        mock_version_file.read_text.return_value = "2.0.0"
        mock_avail.return_value = ["daikin", "hisense", "midea", "mitsubishi", "panasonic"]
        mock_exp.return_value = []
        # All brands were bumped to 2.0.0 during the major all release
        mock_get_ver.return_value = "2.0.0"

        active_tags = ["v1.0.0"]
        pruned_tags = {"v2.0.0"}

        rolled_brands, rolled_fleet = reconcile_brand_versions(
            active_tags=active_tags,
            pruned_tags=pruned_tags,
        )

        # Every brand must roll back from 2.0.0 to 1.0.0
        self.assertEqual(len(rolled_brands), 5)
        for b in mock_avail.return_value:
            self.assertIn(b, rolled_brands)
            self.assertEqual(rolled_brands[b], ("2.0.0", "1.0.0"))
            mock_set_ver.assert_any_call(b, "1.0.0")

        # Fleet baseline ./VERSION must roll back to 1.0.0
        self.assertEqual(rolled_fleet, ("2.0.0", "1.0.0"))
        mock_version_file.write_text.assert_called_with("1.0.0\n", encoding="utf-8")

    @patch("toolchain.config.VERSION_FILE")
    @patch("toolchain.brands.set_brand_version")
    @patch("toolchain.brands.get_brand_version")
    @patch("toolchain.brands.get_available_brands")
    @patch("toolchain.brands.get_available_experimental_brands")
    def test_reconcile_major_all_release_rollback_to_genesis_when_no_prior_tags(
        self, mock_exp, mock_avail, mock_get_ver, mock_set_ver, mock_version_file
    ):
        """
        Verify that deleting the first major all release (v1.0.0) with no prior tags
        rolls back ALL brands and ./VERSION to the genesis baseline (0.0.0).
        """
        mock_version_file.exists.return_value = True
        mock_version_file.read_text.return_value = "1.0.0"
        mock_avail.return_value = ["daikin", "hisense", "midea"]
        mock_exp.return_value = []
        mock_get_ver.return_value = "1.0.0"

        active_tags = []
        pruned_tags = {"v1.0.0"}

        rolled_brands, rolled_fleet = reconcile_brand_versions(
            active_tags=active_tags,
            pruned_tags=pruned_tags,
        )

        self.assertEqual(len(rolled_brands), 3)
        for b in mock_avail.return_value:
            self.assertIn(b, rolled_brands)
            self.assertEqual(rolled_brands[b], ("1.0.0", "0.0.0"))
            mock_set_ver.assert_any_call(b, "0.0.0")

        self.assertEqual(rolled_fleet, ("1.0.0", "0.0.0"))
        mock_version_file.write_text.assert_called_with("0.0.0\n", encoding="utf-8")

    @patch("toolchain.config.VERSION_FILE")
    @patch("toolchain.brands.set_brand_version")
    @patch("toolchain.brands.get_brand_version")
    @patch("toolchain.brands.get_available_brands")
    @patch("toolchain.brands.get_available_experimental_brands")
    def test_reconcile_fleet_rollback_preserves_higher_brand_tag(
        self, mock_exp, mock_avail, mock_get_ver, mock_set_ver, mock_version_file
    ):
        """
        Verify that when a fleet release (v2.0.0) is deleted, a brand with a higher independent
        release tag (e.g. mitsubishi/v2.1.0) retains its higher tag while others roll back.
        """
        mock_version_file.exists.return_value = True
        mock_version_file.read_text.return_value = "2.0.0"
        mock_avail.return_value = ["daikin", "mitsubishi"]
        mock_exp.return_value = []
        mock_get_ver.side_effect = lambda b: "2.1.0" if b == "mitsubishi" else "2.0.0"

        active_tags = ["v1.0.0", "mitsubishi/v2.1.0"]
        pruned_tags = {"v2.0.0"}

        rolled_brands, rolled_fleet = reconcile_brand_versions(
            active_tags=active_tags,
            pruned_tags=pruned_tags,
        )

        # Daikin rolls back from 2.0.0 to 1.0.0
        self.assertIn("daikin", rolled_brands)
        self.assertEqual(rolled_brands["daikin"], ("2.0.0", "1.0.0"))

        # Mitsubishi was already at 2.1.0 (matching mitsubishi/v2.1.0), so it is preserved!
        self.assertNotIn("mitsubishi", rolled_brands)


if __name__ == "__main__":
    unittest.main()
