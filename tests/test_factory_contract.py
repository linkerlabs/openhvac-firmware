"""Drift test: contract/factory_data.json vs modules/hardware/factory_data.h."""
import unittest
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

    def test_unknown_member_type_is_an_error(self):
        broken = HEADER.replace("uint32_t hw_flags;", "float hw_flags;")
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
