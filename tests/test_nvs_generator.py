"""Unit tests for factory data generation, parsing, and CRC calculation."""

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
from production.ops.nvs_generator import (
    FACTORY_MAGIC,
    FACTORY_PAYLOAD_LEN_V1,
    FACTORY_SECTOR_SIZE,
    FACTORY_STRUCT_V1,
    crc16_ccitt,
    generate_factory_data_binary,
    parse_divider_to_q16,
)


class TestNVSGenerator(unittest.TestCase):
    """Test suite for factory data sector encoding, layout, and CRC calculations."""

    def test_crc16_ccitt_standard_vector(self):
        """Verify standard CRC16 CCITT vector against known golden bytes."""
        # Standard ASCII vector "123456789" with initial 0xFFFF -> 0x29B1
        data = b"123456789"
        crc = crc16_ccitt(data, initial=0xFFFF)
        self.assertEqual(crc, 0x29B1)

    def test_parse_divider_to_q16(self):
        """Verify float, milli-unit, and string voltage divider conversions to Q16.16."""
        # 2.0 -> 131072
        self.assertEqual(parse_divider_to_q16(2.0), 131072)
        # 2000 milli-units -> 131072
        self.assertEqual(parse_divider_to_q16(2000), 131072)
        # "2.0" string -> 131072
        self.assertEqual(parse_divider_to_q16("2.0"), 131072)

    def test_factory_data_binary_generation_for_rev1_0(self):
        """Verify that rev1_0 factory sector is generated with exact binary layout."""
        temp_dir = tempfile.mkdtemp()
        try:
            out_bin = Path(temp_dir) / "factory_data.bin"
            result_path = generate_factory_data_binary(
                board="rev1_0",
                output_bin=out_bin,
                device_mac=b"\x12\x34\x56\x78\x9A\xBC",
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

            # Unpack body: mac(6), major(1), minor(1), var(1), yr(1), wk(1), key(1), sku(2), flags(4), vref(2), div(4)
            mac, major, minor, var, yr, wk, key, sku, flags, vref, div = struct.unpack(
                "<6sBBBBBB2sIHI",
                raw[8:32],
            )
            self.assertEqual(mac, b"\x12\x34\x56\x78\x9A\xBC")
            self.assertEqual(major, 1)
            self.assertEqual(minor, 0)
            self.assertEqual(sku, b"OH")
            self.assertEqual(div, 131072)  # 2.0 ratio

            # Signature sits at bytes [32..96]
            sig = raw[32:96]
            self.assertEqual(len(sig), 64)

            # Remainder of 4 KB sector must be 0xFF erased flash
            padding = raw[96:]
            self.assertEqual(padding, b"\xFF" * (FACTORY_SECTOR_SIZE - 96))
        finally:
            shutil.rmtree(temp_dir, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
