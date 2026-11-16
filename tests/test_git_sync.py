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
    @patch("subprocess.run")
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


if __name__ == "__main__":
    unittest.main()
