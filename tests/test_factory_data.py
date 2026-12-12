"""The DIY factory_data packer and data/hardware_variants.json against the contract and the C++ board table."""
import datetime
import struct
import tempfile
import unittest
from pathlib import Path

from toolchain.factory_data import (
    FactoryDataError,
    known_revisions,
    load_contract,
    load_variants,
    pack_block,
    write_sector,
)

DATE = datetime.date(2026, 12, 12)


class FactoryDataPackerTest(unittest.TestCase):
    def test_golden_block(self):
        # Other writers of this block (the factory jig) can pin their first 32 bytes to these.
        block = pack_block("1.1", ["external_antenna"], DATE)
        self.assertEqual(block[:32].hex(), "4856414301002000" "010100" "1a32" "00" "4f48" "08000000" + "00" * 12)
        self.assertEqual(block[32:], bytes(64))

    def test_every_variant_packs(self):
        variants = load_variants()
        self.assertTrue(variants)
        contract = load_contract()
        for name, variant in variants.items():
            with self.subTest(name):
                self.assertEqual(set(variant), {"pcb_rev", "flags"})
                fields = dict(zip(contract["fields"],
                                  struct.unpack(contract["format"], pack_block(variant["pcb_rev"], variant["flags"]))))
                self.assertEqual(f"{fields['pcb_major']}.{fields['pcb_minor']}", variant["pcb_rev"])

    def test_revisions_come_from_the_board_table(self):
        self.assertEqual(known_revisions(), ["1.0", "1.1"])

    def test_unknown_input_is_an_error(self):
        with self.assertRaises(FactoryDataError):
            pack_block("2.0")
        with self.assertRaises(FactoryDataError):
            pack_block("1.0", ["wifi_6"])

    def test_sector_is_one_flash_sector(self):
        with tempfile.TemporaryDirectory() as tmp:
            data = write_sector("rev1.0", "1.0", [], Path(tmp)).read_bytes()
        self.assertEqual(len(data), 4096)
        self.assertEqual(data[96:], b"\xff" * 4000)


if __name__ == "__main__":
    unittest.main()
