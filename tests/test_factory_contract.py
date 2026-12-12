"""Drift test: contract/factory_data.json vs modules/hardware/factory_data.h."""
import struct
import unittest
import zlib
from pathlib import Path

from toolchain.factory_contract import (
    CONTRACT_REL,
    HEADER_REL,
    ContractError,
    build_contract,
    render,
)

REPO_ROOT = Path(__file__).resolve().parent.parent
HEADER = (REPO_ROOT / HEADER_REL).read_text(encoding="utf-8")


class FactoryContractTest(unittest.TestCase):
    def test_committed_contract_matches_header(self):
        committed = (REPO_ROOT / CONTRACT_REL).read_text(encoding="utf-8")
        self.assertEqual(committed, render(build_contract(HEADER)),
                         "run: python toolchain/factory_contract.py --write")

    def test_ap_password_block_layout(self):
        ap = build_contract(HEADER)["ap_password"]
        self.assertEqual((ap["offset"], ap["magic"], ap["struct_version"]), (96, "0x5041484F", 1))
        self.assertEqual(ap["fields"], ["magic", "struct_version", "password_len", "password", "crc32"])
        self.assertEqual(struct.calcsize(ap["format"]), 36)
        # the example block of docs/indepth/security_and_ota_lock.md and tests/cpp/test_ap_password.cpp
        head = struct.pack("<IHH24s", int(ap["magic"], 16), 1, 12, b"TestPass2345")
        block = head + struct.pack("<I", zlib.crc32(head))
        self.assertEqual(block.hex(), "4f48415001000c005465737450617373323334350000000000000000000000001cc81cdf")

    def test_unknown_member_type_is_an_error(self):
        broken = HEADER.replace("uint32_t hw_flags;", "float hw_flags;")
        self.assertNotEqual(broken, HEADER)
        with self.assertRaises(ContractError):
            build_contract(broken)

    def test_a_flag_the_efuse_identity_cannot_hold_is_an_error(self):
        broken = HEADER.replace("(1u << 4), // Optocoupler", "(1u << 8), // Optocoupler")
        self.assertNotEqual(broken, HEADER)
        with self.assertRaises(ContractError):
            build_contract(broken)

    def test_size_disagreement_is_an_error(self):
        broken = HEADER.replace("reserved[12]", "reserved[11]")
        self.assertNotEqual(broken, HEADER)
        with self.assertRaises(ContractError):
            build_contract(broken)


if __name__ == "__main__":
    unittest.main()
