"""Public AC model lookup used by ``build.py --compat``."""

import contextlib
import io
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from toolchain.compatibility import (
    DATA_FILE,
    load_compatibility_database,
    search_compatibility,
)


class CompatibilityLookupTests(unittest.TestCase):
    def test_database_lists_brands_with_firmware_targets(self):
        self.assertTrue(DATA_FILE.is_file())
        db = load_compatibility_database()
        self.assertTrue(db.get("brands"))
        for brand in db["brands"]:
            self.assertTrue(brand.get("firmware_target"), brand.get("name"))

    def test_known_model_is_found(self):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(search_compatibility("MSZ-GL12"), 0)
        self.assertIn("openhvac-mitsubishi", out.getvalue())

    def test_unknown_model_returns_nonzero(self):
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(search_compatibility("ZZZ-NOT-A-MODEL-999"), 1)


if __name__ == "__main__":
    unittest.main()
