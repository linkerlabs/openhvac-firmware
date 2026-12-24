"""Drift test: contract/factory_data.json vs the sources it is generated from (toolchain/factory_contract.py)."""
import hashlib
import struct
import unittest
import zlib
from pathlib import Path

from toolchain.factory_contract import (
    CONTRACT_REL,
    ContractError,
    build_contract,
    read_sources,
    render,
)
from toolchain.factory_data import known_revisions

REPO_ROOT = Path(__file__).resolve().parent.parent
SOURCES = read_sources(REPO_ROOT)
HEADER, EFUSE, BANNER = SOURCES.factory_header, SOURCES.efuse_header, SOURCES.banner


# Ed25519 verification after RFC 8032, only to check the published vector: the standard library has none.
P = 2**255 - 19
L = 2**252 + 27742317777372353535851937790883648493
D = -121665 * pow(121666, -1, P) % P


def _add(a, b):
    (x1, y1), (x2, y2) = a, b
    t = D * x1 * x2 * y1 * y2
    return (x1 * y2 + x2 * y1) * pow(1 + t, -1, P) % P, (y1 * y2 + x1 * x2) * pow(1 - t, -1, P) % P


def _mul(point, n):
    result = (0, 1)
    while n:
        if n & 1:
            result = _add(result, point)
        point, n = _add(point, point), n >> 1
    return result


def _point(data):
    y = int.from_bytes(data, "little")
    sign, y = y >> 255, y & ((1 << 255) - 1)
    xx = (y * y - 1) * pow(D * y * y + 1, -1, P) % P
    x = pow(xx, (P + 3) // 8, P)
    if (x * x - xx) % P:
        x = x * pow(2, (P - 1) // 4, P) % P
    if y >= P or (x * x - xx) % P or (x == 0 and sign):
        raise ValueError("not a point")
    return (P - x if x & 1 != sign else x), y


def _verify(public_key, message, signature):
    r, s = signature[:32], int.from_bytes(signature[32:], "little")
    k = int.from_bytes(hashlib.sha512(r + public_key + message).digest(), "little") % L
    base = _point((4 * pow(5, -1, P) % P).to_bytes(32, "little"))
    return s < L and _mul(base, s) == _add(_point(r), _mul(_point(public_key), k))


class FactoryContractTest(unittest.TestCase):
    def test_committed_contract_matches_header(self):
        committed = (REPO_ROOT / CONTRACT_REL).read_text(encoding="utf-8")
        self.assertEqual(committed, render(build_contract(SOURCES)),
                         "run: python toolchain/factory_contract.py --write")

    def test_ap_password_block_layout(self):
        ap = build_contract(SOURCES)["ap_password"]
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
            build_contract(SOURCES._replace(factory_header=broken))

    def test_a_flag_the_efuse_identity_cannot_hold_is_an_error(self):
        broken = HEADER.replace("(1u << 4), // Optocoupler", "(1u << 8), // Optocoupler")
        self.assertNotEqual(broken, HEADER)
        with self.assertRaises(ContractError):
            build_contract(SOURCES._replace(factory_header=broken))

    def test_size_disagreement_is_an_error(self):
        broken = HEADER.replace("reserved[12]", "reserved[11]")
        self.assertNotEqual(broken, HEADER)
        with self.assertRaises(ContractError):
            build_contract(SOURCES._replace(factory_header=broken))

    def test_a_changed_efuse_layout_is_an_error_until_the_examples_follow(self):
        for old, new in (("uint8_t  hw_flags{0};", "uint8_t  hw_variant{0};"), ("uint8_t  mfg_week{1};", "uint16_t mfg_week{1};")):
            broken = EFUSE.replace(old, new)
            self.assertNotEqual(broken, EFUSE)
            with self.assertRaises(ContractError):
                build_contract(SOURCES._replace(efuse_header=broken))

    def test_a_changed_boot_line_changes_the_contract_or_is_an_error(self):
        lowercase = BANNER.replace("hw=0x%02X", "hw=0x%02x")
        self.assertNotEqual(lowercase, BANNER)
        self.assertNotEqual(build_contract(SOURCES._replace(banner=lowercase)), build_contract(SOURCES))
        for new in ("flags=0x%02X", ""):  # renamed, removed
            with self.assertRaises(ContractError):
                build_contract(SOURCES._replace(banner=BANNER.replace("hw=0x%02X", new)))

    def test_hotspot_name_follows_the_sources(self):
        spec = build_contract(SOURCES)["setup_hotspot"]
        self.assertEqual((spec["ssid_base"], spec["ssid_format"]), ("OpenHVAC Setup", "OpenHVAC <MAC6> Setup"))
        renamed = SOURCES._replace(composer=SOURCES.composer.replace('friendly_name = "OpenHVAC"', 'friendly_name = "Other"'))
        self.assertEqual(build_contract(renamed)["setup_hotspot"]["ssid_format"], "Other <MAC6> Setup")
        for broken in (
            SOURCES._replace(common_yaml=SOURCES.common_yaml.replace("${friendly_name} Setup", "${friendly_name} AP")),
            SOURCES._replace(hotspot=SOURCES.hotspot.replace("Setup hotspot name: ", "AP name: ")),
        ):
            with self.assertRaises(ContractError):
                build_contract(broken)

    def test_signature_example_verifies(self):
        example = build_contract(SOURCES)["signature"]["example"]
        key, message, signature = (bytes.fromhex(example[k]) for k in ("test_public_key_hex", "message_hex", "signature_hex"))
        self.assertTrue(_verify(key, message, signature))
        other_mac = message[:-1] + bytes([message[-1] ^ 1])
        self.assertFalse(_verify(key, other_mac, signature))

    def test_signed_message_is_prefix_block_mac(self):
        spec = build_contract(SOURCES)["signature"]
        example = spec["example"]
        message = bytes.fromhex(example["message_hex"])
        mac = bytes.fromhex(example["mac"].replace(":", ""))
        self.assertEqual(message, spec["prefix"].encode("ascii") + bytes.fromhex(example["block_hex"]) + mac)
        self.assertEqual((len(message), spec["message_len"]), (53, 53))
        doc = (REPO_ROOT / "docs/indepth/device_authenticity_v2.md").read_text(encoding="utf-8")
        self.assertIn(spec["prefix"], doc)

    def test_a_changed_block_layout_is_an_error_until_the_signature_follows(self):
        for old, new in (
            ("uint8_t  pcb_major;", "uint8_t  pcb_minor_x;"),
            ("#define FACTORY_STRUCT_V1   1u", "#define FACTORY_STRUCT_V1   2u"),
        ):
            broken = HEADER.replace(old, new)
            self.assertNotEqual(broken, HEADER)
            with self.assertRaises(ContractError):
                build_contract(SOURCES._replace(factory_header=broken))

    def test_pcb_revisions(self):
        self.assertEqual(build_contract(SOURCES)["pcb_revisions"], known_revisions())
        variants = SOURCES.board_variants
        line = ".rev_minor         = 1,"
        for broken in (
            variants.replace(line, ""),  # removed
            variants.replace(line, "").replace('.rev_name          = "Rev 1.1",', f'.rev_name          = "Rev 1.1",\n    {line}'),
            variants.replace(line, ".rev_minor         = 0,"),  # duplicate, and no 1.1 for the eFuse example
        ):
            self.assertNotEqual(broken, variants)
            with self.assertRaises(ContractError):
                build_contract(SOURCES._replace(board_variants=broken))


if __name__ == "__main__":
    unittest.main()
