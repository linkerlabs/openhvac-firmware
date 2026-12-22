"""Unit tests for HVAC brand configurations and driver definitions."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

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
from toolchain.recipes import (
    load_brand_uart_base,
)


class TestBrandConfigs(unittest.TestCase):
    """Test suite ensuring all brand profiles adhere to project standards."""

    EXPECTED_PRODUCTION_BRANDS = [
        "hisense",
        "mitsubishi",
    ]

    EXPECTED_EXPERIMENTAL_BRANDS = [
        "daikin",
        "hisense_akrabi",
        "midea",
        "panasonic",
    ]

    # Experimental brands held to the production brand rules, so they can be promoted back unchanged
    PROMOTABLE_BRANDS = [
        "daikin",
        "midea",
        "panasonic",
    ]

    def test_production_brand_catalog(self):
        """Verify all expected production HVAC brands are discovered."""
        brands = get_available_brands()
        for expected in self.EXPECTED_PRODUCTION_BRANDS:
            self.assertIn(expected, brands, f"Missing brand: {expected}")

    def test_experimental_brand_catalog(self):
        """Experimental brands are discovered, resolve to yaml/experimental/ and are not part of production."""
        experimental = get_available_experimental_brands()
        for expected in self.EXPECTED_EXPERIMENTAL_BRANDS:
            self.assertIn(expected, experimental, f"Missing experimental brand: {expected}")
            self.assertNotIn(expected, get_available_brands())
            self.assertEqual(resolve_brand_file(expected)[1], "experimental")

    def test_promotable_brands_keep_a_valid_uart_base(self):
        """The composer validates the UART base of production brands only; keep the promotable ones valid too."""
        for brand in self.PROMOTABLE_BRANDS:
            self.assertGreater(load_brand_uart_base(brand, EXPERIMENTAL_DIR)["baud"], 0)

    def test_brand_metadata_and_substitutions(self):
        """Ensure each brand defines clean brand name and integration."""
        required_substitutions = [
            "hvac_brand_name",
            "hvac_integration",
            "hvac_lib_version",
            "hvac_diagnostic_tags",
        ]

        for brand in get_available_brands() + get_available_experimental_brands():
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

    def test_hvac_libraries_are_pinned_to_the_commit_of_their_version(self):
        """A tag can be moved, a commit cannot; the tag comment must match the version the firmware reports."""
        for brand in get_available_brands() + get_available_experimental_brands():
            content = resolve_brand_file(brand)[0].read_text(encoding="utf-8")
            if "type: git" not in content:
                continue
            with self.subTest(brand=brand):
                version = re.search(r'hvac_lib_version:\s*"([^"]+)"', content).group(1)
                self.assertEqual(re.findall(r"^\s*ref:\s*[0-9a-f]{40}\s+#\s+(\S+)\s*$", content, re.M), [version])
                self.assertEqual(len(re.findall(r"^\s*ref:", content, re.M)), 1)

    def test_no_framework_overrides_in_brands(self):
        """
        Critical guardrail: Brand configurations must NOT override the board's
        underlying framework unless explicitly required and whitelisted for upstream driver compatibility
        (e.g. Hisense RS-485 akrabi/hisense_ac_esphome requiring esp-idf due to protocol enum constraints).
        """
        ALLOWED_FRAMEWORK_OVERRIDES = {
            "hisense": "esp-idf",
            "hisense_akrabi": "esp-idf",
        }

        for brand in get_available_brands() + get_available_experimental_brands():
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
        for brand in self.EXPECTED_PRODUCTION_BRANDS + self.PROMOTABLE_BRANDS:
            content = resolve_brand_file(brand)[0]
            text = Path(content).read_text(encoding="utf-8")
            self.assertNotRegex(text, r"bytes:\s*\d+", f"Brand '{brand}' hardcodes UART debug bytes")
            self.assertIn("bytes: ${hvac_debug_bytes}", text)

    def test_brand_name_names_the_ac_not_the_driver_author(self):
        """Users see hvac_brand_name; the library is credited by hvac_integration ("author/repository")."""
        for brand in get_available_brands() + get_available_experimental_brands():
            content = resolve_brand_file(brand)[0].read_text(encoding="utf-8")
            name = re.search(r'hvac_brand_name:\s*"([^"]+)"', content).group(1)
            author = re.search(r'hvac_integration:\s*"([^"/]+)', content).group(1)
            with self.subTest(brand=brand):
                self.assertNotIn(author.lower(), name.lower())

    def test_hisense_memory_switch_stays_hidden(self):
        """The driver's Memory switch replaces any mode chosen while the unit is off, so Home Assistant must not offer it."""
        content = resolve_brand_file("hisense")[0].read_text(encoding="utf-8")
        self.assertRegex(content, r'\n    memory_switch:\n      name: "Memory"\n      internal: true\n')

    def test_brand_driver_info_resolver(self):
        """Verify driver info extraction returns non-empty origin metadata."""
        for brand in self.EXPECTED_PRODUCTION_BRANDS + self.PROMOTABLE_BRANDS:
            info = get_brand_driver_info(brand)
            self.assertIn("source", info)
            self.assertIn("ref", info)
            self.assertTrue(len(info["source"]) > 0)
            self.assertTrue(len(info["ref"]) > 0)


if __name__ == "__main__":
    unittest.main()
