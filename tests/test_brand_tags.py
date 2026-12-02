"""Every brand slug must map to a distinct recipe brand tag (CRC-8 of the slug, poly 0x07, init 0).

The NVS recipe record carries only this 8-bit tag. Two brands with the same tag would let one brand's saved recipe apply
to the other after a brand switch. The C++ test keeps its own list of slugs; this test keeps that list equal to
yaml/brands/*.yaml and yaml/experimental/*.yaml (experimental images install on the same boards) and re-derives the
tags independently of the C++ code.
"""

import re
import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT))


def hvac_crc8(text: str) -> int:
    crc = 0
    for byte in text.encode("ascii"):
        crc ^= byte
        for _ in range(8):
            crc = ((crc << 1) ^ 0x07) & 0xFF if crc & 0x80 else (crc << 1) & 0xFF
    return crc


def brand_slugs() -> list[str]:
    return sorted(path.stem for folder in ("brands", "experimental") for path in (REPO_ROOT / "yaml" / folder).glob("*.yaml"))


class TestBrandTags(unittest.TestCase):
    def test_brand_tags_are_distinct(self):
        slugs = brand_slugs()
        self.assertGreater(len(slugs), 1)
        tags = {slug: hvac_crc8(slug) for slug in slugs}
        self.assertEqual(len(set(tags.values())), len(slugs), f"brand tag collision: {tags}")

    def test_cpp_collision_guard_lists_every_brand(self):
        source = (REPO_ROOT / "tests" / "cpp" / "test_hvac_config.cpp").read_text(encoding="utf-8")
        match = re.search(r"kKnownBrands\[\]\s*=\s*\{([^}]*)\}", source)
        self.assertIsNotNone(match, "kKnownBrands list not found in test_hvac_config.cpp")
        listed = sorted(re.findall(r'"([^"]+)"', match.group(1)))
        self.assertEqual(listed, brand_slugs(), "update kKnownBrands in tests/cpp/test_hvac_config.cpp")


if __name__ == "__main__":
    unittest.main()
