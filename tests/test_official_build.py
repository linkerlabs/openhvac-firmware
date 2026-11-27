"""A build is official only when the production pipeline asks for it AND the git tree is clean."""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from toolchain.git_tracker import resolve_official_flag


class TestOfficialBuildFlag(unittest.TestCase):
    def test_clean_production_build_is_official(self):
        for value in ("1", "true", "YES", " yes "):
            with self.subTest(value=value):
                self.assertEqual(resolve_official_flag(value, dirty=False), 1)

    def test_dirty_tree_is_never_official(self):
        self.assertEqual(resolve_official_flag("1", dirty=True), 0)

    def test_developer_build_is_not_official(self):
        for value in ("", "0", "false", "no"):
            with self.subTest(value=value):
                self.assertEqual(resolve_official_flag(value, dirty=False), 0)


if __name__ == "__main__":
    unittest.main()
