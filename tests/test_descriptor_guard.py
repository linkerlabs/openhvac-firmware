"""The build must fail when the app image has no valid OpenHVAC descriptor at offset 0x120.

The device reads exactly those 80 bytes of the inactive slot and rejects any image without them, so an image that fails
here could never be installed over the air.
"""

import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from toolchain.binary_inspector import (
    MAGIC_OPENHVAC_DESC,
    OPENHVAC_DESC_OFFSET_APP,
    DescriptorGuardError,
    check_fixed_offset_descriptor,
    verify_fixed_offset_descriptor,
)


def make_descriptor(magic=MAGIC_OPENHVAC_DESC, struct_version=1, brand=b"mitsubishi", version=b"0.1.0-alpha.6") -> bytes:
    return struct.pack(
        "<IBBH16s16s16s12s12s",
        magic,
        struct_version,
        1,
        0,
        brand,
        version,
        b"c71e371",
        b"Nov 27 2026",
        b"12:00:00",
    )


def make_image(descriptor: bytes, offset: int = OPENHVAC_DESC_OFFSET_APP, size: int = 0x1000) -> bytes:
    image = bytearray(b"\xFF" * size)
    image[offset : offset + len(descriptor)] = descriptor
    return bytes(image)


class TestDescriptorGuard(unittest.TestCase):
    def test_descriptor_layout_is_80_bytes(self):
        self.assertEqual(len(make_descriptor()), 80)
        self.assertEqual(OPENHVAC_DESC_OFFSET_APP, 0x120)

    def test_good_image_passes(self):
        self.assertIsNone(check_fixed_offset_descriptor(make_image(make_descriptor())))

    def test_bad_images_fail(self):
        cases = {
            "wrong magic": make_image(make_descriptor(magic=0x12345678)),
            "wrong struct version": make_image(make_descriptor(struct_version=2)),
            "empty brand": make_image(make_descriptor(brand=b"")),
            "unterminated brand": make_image(make_descriptor(brand=b"A" * 16)),
            "unterminated version": make_image(make_descriptor(version=b"1" * 16)),
            "descriptor shifted by 4 bytes": make_image(make_descriptor(), offset=OPENHVAC_DESC_OFFSET_APP + 4),
            "descriptor elsewhere (no scanning)": make_image(make_descriptor(), offset=0x400),
            "erased flash": b"\xFF" * 0x1000,
            "truncated image": make_image(make_descriptor())[: OPENHVAC_DESC_OFFSET_APP + 40],
        }
        for name, image in cases.items():
            with self.subTest(name):
                self.assertIsNotNone(check_fixed_offset_descriptor(image))

    def test_verify_on_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            good = Path(tmp) / "good.ota.bin"
            bad = Path(tmp) / "bad.ota.bin"
            good.write_bytes(make_image(make_descriptor()))
            bad.write_bytes(make_image(make_descriptor(magic=0)))

            verify_fixed_offset_descriptor(good)  # no exception
            with self.assertRaises(DescriptorGuardError) as ctx:
                verify_fixed_offset_descriptor(bad)
            self.assertIn("bad.ota.bin", str(ctx.exception))
            self.assertIn("0x120", str(ctx.exception))


if __name__ == "__main__":
    unittest.main()
