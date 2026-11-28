"""Unit tests for HVAC brand configurations and driver definitions."""

import sys
from pathlib import Path

_THIS_DIR = Path(__file__).resolve().parent
_PROD = _THIS_DIR.parent if (_THIS_DIR.parent / "toolchain").exists() else _THIS_DIR.parent / "production"
if _PROD.exists() and str(_PROD) not in sys.path:
    sys.path.insert(0, str(_PROD))

import re
import unittest
from toolchain.config import (
    BRANDS_DIR,
    EXPERIMENTAL_DIR,
    get_available_brands,
    get_available_experimental_brands,
    get_brand_driver_info,
    resolve_brand_file,
)


class TestBrandConfigs(unittest.TestCase):
    """Test suite ensuring all brand profiles adhere to project standards."""

    EXPECTED_PRODUCTION_BRANDS = [
        "daikin",
        "hisense",
        "midea",
        "mitsubishi",
        "panasonic",
    ]

    def test_production_brand_catalog(self):
        """Verify all expected production HVAC brands are discovered."""
        brands = get_available_brands()
        for expected in self.EXPECTED_PRODUCTION_BRANDS:
            self.assertIn(expected, brands, f"Missing brand: {expected}")

    def test_brand_metadata_and_substitutions(self):
        """Ensure each brand defines clean brand name, protocol port, and integration."""
        required_substitutions = [
            "hvac_brand_name",
            "hvac_protocol_port",
            "hvac_integration",
            "hvac_lib_version",
            "hvac_diagnostic_tags",
        ]

        for brand in get_available_brands():
            path, category = resolve_brand_file(brand)
            content = path.read_text(encoding="utf-8")

            for sub in required_substitutions:
                pattern = rf"{sub}:\s*['\"]?([^'\"\n]+)['\"]?"
                match = re.search(pattern, content)
                self.assertIsNotNone(
                    match,
                    f"Brand '{brand}' ({path.name}) is missing required substitution '{sub}'",
                )
                val = match.group(1).strip()
                self.assertTrue(
                    len(val) > 0,
                    f"Brand '{brand}' has empty substitution '{sub}'",
                )

    def test_no_framework_overrides_in_brands(self):
        """
        Critical guardrail: Brand configurations must NOT override the board's
        underlying framework unless explicitly required and whitelisted for upstream driver compatibility
        (e.g. Hisense RS-485 akrabi/hisense_ac_esphome requiring esp-idf due to protocol enum constraints).
        """
        ALLOWED_FRAMEWORK_OVERRIDES = {
            "hisense": "esp-idf",
        }

        for brand in get_available_brands():
            if brand in ALLOWED_FRAMEWORK_OVERRIDES:
                continue

            path, _ = resolve_brand_file(brand)
            content = path.read_text(encoding="utf-8")

            # Check if any non-whitelisted brand attempts to override framework type
            self.assertNotRegex(
                content,
                r"framework:\s*\n\s*type:",
                f"Brand '{brand}' illegally overrides hardware framework! Board profile is single source of truth.",
            )

    def test_hvac_debug_bytes_is_shared_and_covers_the_coalescer(self):
        """The UART debug flush size is defined once (common.yaml, >= 256 B) and every brand references it."""
        common = (BRANDS_DIR.parent / "services" / "common.yaml").read_text(encoding="utf-8")
        match = re.search(r'hvac_debug_bytes:\s*"(\d+)"', common)
        self.assertIsNotNone(match, "hvac_debug_bytes substitution missing from yaml/services/common.yaml")
        self.assertGreaterEqual(int(match.group(1)), 256, "must match RxFrameCoalescer::MAX_BYTES")
        for brand in self.EXPECTED_PRODUCTION_BRANDS:
            content = resolve_brand_file(brand)[0]
            text = Path(content).read_text(encoding="utf-8")
            self.assertNotRegex(text, r"bytes:\s*\d+", f"Brand '{brand}' hardcodes UART debug bytes")
            self.assertIn("bytes: ${hvac_debug_bytes}", text)

    def test_brand_driver_info_resolver(self):
        """Verify driver info extraction returns non-empty origin metadata."""
        for brand in self.EXPECTED_PRODUCTION_BRANDS:
            info = get_brand_driver_info(brand)
            self.assertIn("source", info)
            self.assertIn("ref", info)
            self.assertTrue(len(info["source"]) > 0)
            self.assertTrue(len(info["ref"]) > 0)


if __name__ == "__main__":
    unittest.main()
