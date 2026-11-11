"""Unit tests for the dynamic YAML composer."""

import sys
from pathlib import Path

_THIS_DIR = Path(__file__).resolve().parent
_PROD = _THIS_DIR.parent if (_THIS_DIR.parent / "toolchain").exists() else _THIS_DIR.parent / "production"
if _PROD.exists() and str(_PROD) not in sys.path:
    sys.path.insert(0, str(_PROD))

import re
import unittest
from toolchain.composer import compose_target
from toolchain.config import (
    CONFIGS_DIR,
    get_available_brands,
)


class TestComposer(unittest.TestCase):
    """Test suite for toolchain.composer dynamic YAML generation."""

    def test_composed_structure_for_all_brands(self):
        """Ensure composer generates clean, decoupled configurations for every brand."""
        for brand in get_available_brands():
            composed_path = compose_target(brand, "rev1_0", "1.0.0", "20261108-1200")
            self.assertTrue(composed_path.exists())

            content = composed_path.read_text(encoding="utf-8")

            # Must have clean device friendly name "<Brand> - OpenHVAC" (without MAC clutter)
            expected_friendly_name = f'friendly_name: "{brand.replace("_", " ").title()} - OpenHVAC"'
            self.assertIn(expected_friendly_name, content)

            # Must have static node name "openhvac" across all brands
            self.assertIn('name: "openhvac"', content)

            # Must have brand-isolated build application name
            expected_app_name = f'app_name: "openhvac-{brand.replace("_", "-")}"'
            self.assertIn(expected_app_name, content)

            # Must reference core services cleanly
            self.assertIn("!include ../../yaml/services/common.yaml", content)
            self.assertIn("!include ../../yaml/services/core.yaml", content)

            # Never inject dynamic build timestamps into substitutions (cache stability rule)
            self.assertNotRegex(
                content,
                r"substitutions:.*build_time",
                f"Brand '{brand}' illegally injected dynamic timestamp into substitutions!",
            )


if __name__ == "__main__":
    unittest.main()
