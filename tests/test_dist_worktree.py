"""Artifacts of a build run from a linked worktree must land in the main tree's dist/."""

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from toolchain.config import (
    DIST_DIR_ENV_VAR,
    resolve_dist_roots,
    resolve_main_worktree_root,
)


class MainWorktreeResolutionTests(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.base = Path(self._tmp.name).resolve()

    def _make_linked_worktree(self, commondir_text: str = "../..", relative_gitdir: bool = False):
        main = self.base / "main"
        wt_meta = main / ".git" / "worktrees" / "agent-x"
        wt_meta.mkdir(parents=True)
        (wt_meta / "commondir").write_text(commondir_text + "\n", encoding="utf-8")
        wt = main / ".claude" / "worktrees" / "agent-x"
        wt.mkdir(parents=True)
        gitdir = Path("../../../.git/worktrees/agent-x") if relative_gitdir else wt_meta
        (wt / ".git").write_text(f"gitdir: {gitdir}\n", encoding="utf-8")
        return main, wt

    def test_linked_worktree_resolves_to_main(self):
        main, wt = self._make_linked_worktree()
        self.assertEqual(resolve_main_worktree_root(wt), main)

    def test_linked_worktree_relative_gitdir(self):
        main, wt = self._make_linked_worktree(relative_gitdir=True)
        self.assertEqual(resolve_main_worktree_root(wt), main)

    def test_absolute_commondir(self):
        main = self.base / "main"
        wt_meta = main / ".git" / "worktrees" / "w"
        wt_meta.mkdir(parents=True)
        (wt_meta / "commondir").write_text(str(main / ".git"), encoding="utf-8")
        wt = self.base / "elsewhere" / "w"
        wt.mkdir(parents=True)
        (wt / ".git").write_text(f"gitdir: {wt_meta}\n", encoding="utf-8")
        self.assertEqual(resolve_main_worktree_root(wt), main)

    def test_normal_repo_returns_itself(self):
        repo = self.base / "repo"
        (repo / ".git").mkdir(parents=True)
        self.assertEqual(resolve_main_worktree_root(repo), repo)

    def test_no_metadata_returns_itself(self):
        repo = self.base / "zip"
        repo.mkdir()
        self.assertEqual(resolve_main_worktree_root(repo), repo)

    def test_submodule_gitfile_without_commondir_returns_itself(self):
        sub = self.base / "sub"
        sub.mkdir()
        modules = self.base / "super" / ".git" / "modules" / "sub"
        modules.mkdir(parents=True)
        (sub / ".git").write_text(f"gitdir: {modules}\n", encoding="utf-8")
        self.assertEqual(resolve_main_worktree_root(sub), sub)

    def test_garbage_or_dangling_gitfile_returns_itself(self):
        repo = self.base / "bad"
        repo.mkdir()
        (repo / ".git").write_text("not a gitdir line\n", encoding="utf-8")
        self.assertEqual(resolve_main_worktree_root(repo), repo)
        (repo / ".git").write_text(f"gitdir: {self.base / 'missing'}\n", encoding="utf-8")
        self.assertEqual(resolve_main_worktree_root(repo), repo)

    def test_dist_roots_in_linked_worktree(self):
        main, wt = self._make_linked_worktree()
        dist, archives, redirected = resolve_dist_roots(wt, env={})
        self.assertEqual(dist, main / "dist")
        self.assertEqual(archives, main / "archives")
        self.assertTrue(redirected)

    def test_dist_roots_in_normal_repo(self):
        repo = self.base / "repo"
        (repo / ".git").mkdir(parents=True)
        dist, archives, redirected = resolve_dist_roots(repo, env={})
        self.assertEqual(dist, repo / "dist")
        self.assertEqual(archives, repo / "archives")
        self.assertFalse(redirected)

    def test_env_override_has_highest_precedence(self):
        _, wt = self._make_linked_worktree()
        custom = self.base / "custom_out" / "dist"
        dist, archives, redirected = resolve_dist_roots(wt, env={DIST_DIR_ENV_VAR: str(custom)})
        self.assertEqual(dist, custom)
        self.assertEqual(archives, custom.parent / "archives")
        self.assertTrue(redirected)

    def test_blank_env_override_is_ignored(self):
        repo = self.base / "repo"
        (repo / ".git").mkdir(parents=True)
        dist, _, redirected = resolve_dist_roots(repo, env={DIST_DIR_ENV_VAR: "  "})
        self.assertEqual(dist, repo / "dist")
        self.assertFalse(redirected)


if __name__ == "__main__":
    unittest.main()
