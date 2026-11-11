"""Unit tests for NVS generation and CRC calculation."""

import sys
from pathlib import Path

_THIS_DIR = Path(__file__).resolve().parent
_PROD = _THIS_DIR.parent if (_THIS_DIR.parent / "toolchain").exists() else _THIS_DIR.parent / "production"
if _PROD.exists() and str(_PROD) not in sys.path:
    sys.path.insert(0, str(_PROD))

import unittest
from toolchain.config import load_board_profile
from production.ops.nvs_generator import (
    build_nvs_entries,
    crc16_ccitt,
)


class TestNVSGenerator(unittest.TestCase):
    """Test suite for NVS silicon identity encoding and CRC calculations."""

    def test_crc16_ccitt_standard_vector(self):
        """Verify standard CRC16 CCITT vector against known golden bytes."""
        # Standard ASCII vector "123456789" with initial 0xFFFF -> 0x29B1
        data = b"123456789"
        crc = crc16_ccitt(data, initial=0xFFFF)
        self.assertEqual(crc, 0x29B1)

    def test_nvs_entries_encoding_for_rev1_0(self):
        """Verify that rev1_0 NVS dictionary properly expands into valid NVS entries."""
        nvs_data, _, _ = load_board_profile("rev1_0")
        entries = build_nvs_entries(nvs_data)

        keys = [e[0] for e in entries]
        self.assertIn("board_name", keys)
        self.assertIn("board_rev_major", keys)
        self.assertIn("board_rev_minor", keys)
        self.assertIn("cal_vref", keys)
        self.assertIn("cal_divider", keys)
        self.assertIn("schema_version", keys)

        # Ensure board_rev string is NOT in NVS (strictly 2-byte major/minor integers)
        self.assertNotIn("board_rev", keys)


if __name__ == "__main__":
    unittest.main()
