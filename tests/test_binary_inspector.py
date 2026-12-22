"""Which brand an image resolves to: two Hisense integrations share the name users see."""

import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from toolchain.binary_inspector import (
    MAGIC_ESP_APP_DESC,
    MAGIC_OPENHVAC_DESC,
    inspect_binary,
)


def inspect_image(brand: str | None, strings: bytes = b"") -> dict:
    """A minimal app image: the ESP-IDF app descriptor, then the OpenHVAC one (brand None: without it)."""
    data = struct.pack("<I", MAGIC_ESP_APP_DESC).ljust(256, b"\0")
    if brand is not None:
        data += struct.pack("<IBBH16s16s16s12s12s", MAGIC_OPENHVAC_DESC, 1, 1, 0, brand.encode(), b"0.1.0", b"", b"", b"")
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "image.bin"
        path.write_bytes(data + strings + b"\0" * 64)
        return inspect_binary(path)


class TestBrandResolution(unittest.TestCase):
    def test_the_descriptor_key_decides(self):
        info = inspect_image("hisense", b"Hisense\0")
        self.assertEqual((info["brand"], info["brand_name"]), ("hisense", "Hisense"))
        self.assertEqual(inspect_image("hisense_akrabi", b"Hisense\0")["brand"], "hisense_akrabi")

    def test_a_shared_name_is_not_guessed_without_a_descriptor(self):
        self.assertEqual(inspect_image(None, b"Hisense\0")["brand"], "unknown")


if __name__ == "__main__":
    unittest.main()
