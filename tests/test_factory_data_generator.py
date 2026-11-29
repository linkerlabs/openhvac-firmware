"""Unit tests for factory data generation, inspection, and Q16.16 calculation."""

import shutil
import struct
import sys
import tempfile
import unittest
from pathlib import Path

_THIS_DIR = Path(__file__).resolve().parent
_PROD = _THIS_DIR.parent if (_THIS_DIR.parent / "toolchain").exists() else _THIS_DIR.parent / "production"
if _PROD.exists() and str(_PROD) not in sys.path:
    sys.path.insert(0, str(_PROD))

from toolchain.config import load_board_profile
from production.ops.factory_data_generator import (
    FACTORY_MAGIC,
    FACTORY_PAYLOAD_LEN_V1,
    FACTORY_SECTOR_SIZE,
    FACTORY_STRUCT_V1,
    generate_factory_data_binary,
    inspect_factory_data_sector,
    parse_divider_to_q16,
)


class TestFactoryDataGenerator(unittest.TestCase):
    """Test suite for factory data sector encoding, layout, and inspection."""

    def test_parse_divider_to_q16(self):
        """Verify float, milli-unit, and string voltage divider conversions to Q16.16."""
        self.assertEqual(parse_divider_to_q16(2.0), 131072)
        self.assertEqual(parse_divider_to_q16(2000), 131072)
        self.assertEqual(parse_divider_to_q16("2.0"), 131072)

    def test_factory_data_binary_generation_for_rev1_0(self):
        """Verify that rev1_0 factory sector is generated with exact binary layout."""
        temp_dir = tempfile.mkdtemp()
        try:
            out_bin = Path(temp_dir) / "factory_data.bin"
            result_path = generate_factory_data_binary(
                board="rev1_0",
                output_bin=out_bin,
            )
            self.assertTrue(result_path.exists())
            raw = result_path.read_bytes()

            # Sector size must be exactly 4 KB
            self.assertEqual(len(raw), FACTORY_SECTOR_SIZE)

            # Header unpack: magic (uint32), struct_version (uint16), payload_len (uint16)
            magic, struct_ver, payload_len = struct.unpack("<IHH", raw[:8])
            self.assertEqual(magic, FACTORY_MAGIC)
            self.assertEqual(struct_ver, FACTORY_STRUCT_V1)
            self.assertEqual(payload_len, FACTORY_PAYLOAD_LEN_V1)

            # Unpack body: major(1), minor(1), var(1), yr(1), wk(1), key(1), sku(2), flags(4), reserved(12)
            major, minor, var, yr, wk, key, sku, flags, reserved = struct.unpack(
                "<BBBBBB2sI12s",
                raw[8:32],
            )
            self.assertEqual(major, 1)
            self.assertEqual(minor, 0)
            self.assertEqual(sku, b"OH")
            self.assertEqual(reserved, b"\x00" * 12)

            # Signature sits at bytes [32..96]
            sig = raw[32:96]
            self.assertEqual(len(sig), 64)

            # Remainder of 4 KB sector must be 0xFF erased flash
            padding = raw[96:]
            self.assertEqual(padding, b"\xFF" * (FACTORY_SECTOR_SIZE - 96))

            # Test decoder/inspector function
            info = inspect_factory_data_sector(raw)
            self.assertEqual(info["board_rev"], "1.0")
            self.assertEqual(info["sku"], "OH")
            self.assertEqual(info["struct_version"], 1)
        finally:
            shutil.rmtree(temp_dir, ignore_errors=True)

    def test_unsigned_block_carries_64_zero_bytes_and_a_given_signature_is_kept(self):
        """Unsigned dev blocks must not look signed (no digest placeholder); the jig's signature passes through."""
        temp_dir = tempfile.mkdtemp()
        try:
            out_bin = Path(temp_dir) / "factory_data.bin"
            raw = generate_factory_data_binary(board="rev1_0", output_bin=out_bin).read_bytes()
            self.assertEqual(raw[32:96], b"\x00" * 64)
            self.assertEqual(inspect_factory_data_sector(raw)["signature_hex"], "00" * 64)

            jig_sig = bytes(range(1, 65))
            raw = generate_factory_data_binary(board="rev1_0", output_bin=out_bin, signature_bytes=jig_sig).read_bytes()
            self.assertEqual(raw[32:96], jig_sig)

            with self.assertRaises(ValueError):
                generate_factory_data_binary(board="rev1_0", output_bin=out_bin, signature_bytes=bytes(63))
        finally:
            shutil.rmtree(temp_dir, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
