"""The DIY factory_data packer and data/hardware_variants.json against the contract and the C++ board table."""
import datetime
import struct
import tempfile
import unittest
import zlib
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
        head = bytes.fromhex("4856414302002000" "010100" "1a32" "00" "4f48" "08000000" + "00" * 8)
        self.assertEqual(block[:32], head + struct.pack("<I", zlib.crc32(head)))
        self.assertEqual(block[32:], bytes(64))

    def test_independent_vectors(self):
        # Computed independently of the packer (OH, 2027-W05, key 0, Rev 1.1); the C++ tests hold the same bytes.
        date = datetime.date.fromisocalendar(2027, 5, 1)
        prefix = "4856414302002000" "010100" "1b05" "00" "4f48"
        for flags, tail in (
            ([], "00000000" + "00" * 8 + "badd29c6"),
            (["rs485_transceiver"], "02000000" + "00" * 8 + "2543122a"),
        ):
            with self.subTest(flags):
                self.assertEqual(pack_block("1.1", flags, date)[:32].hex(), prefix + tail)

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
        for removed in ("inverting_shifter", "opto_isolated"):
            with self.subTest(removed), self.assertRaises(FactoryDataError):
                pack_block("1.0", [removed])

    def test_sector_is_one_flash_sector(self):
        with tempfile.TemporaryDirectory() as tmp:
            data = write_sector("rev1.0", "1.0", [], Path(tmp)).read_bytes()
        self.assertEqual(len(data), 4096)
        self.assertEqual(data[96:], b"\xff" * 4000)


if __name__ == "__main__":
    unittest.main()
