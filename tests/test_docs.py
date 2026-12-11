"""The documentation matches the repository: links, paths, stale names, nothing orphaned (scripts/check_docs.py)."""

import io
import sys
import unittest
from contextlib import redirect_stdout
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))

import check_docs  # noqa: E402


class DocsTest(unittest.TestCase):
    def test_docs_are_consistent(self):
        out = io.StringIO()
        with redirect_stdout(out):
            code = check_docs.main()
        self.assertEqual(code, 0, out.getvalue())


if __name__ == "__main__":
    unittest.main()
