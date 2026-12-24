"""Drift test: contract/factory_data.json and docs/reference/identity_layout.md vs the sources they are generated from."""
import hashlib
import re
import struct
import unittest
import zlib
from pathlib import Path

from toolchain.factory_contract import (
    CONTRACT_REL,
    DOC_REL,
    ContractError,
    build_contract,
    build_doc,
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

    def test_block_examples_and_crc_description(self):
        contract = build_contract(SOURCES)
        self.assertEqual((contract["struct_version"], contract["payload_len"]), (2, 32))
        self.assertEqual(contract["models"], {"openhvac": "OH"})
        covers = contract["crc32"]["covers_bytes"]
        self.assertEqual(covers, 28)
        for example in contract["examples"]:
            block = bytes.fromhex(example["hex"])
            fields = dict(zip(contract["fields"], struct.unpack(contract["format"], block)))
            self.assertEqual(fields["crc32"], zlib.crc32(block[:covers]))
            self.assertEqual(f"0x{fields['crc32']:08X}", example["crc32"])
            self.assertEqual(fields["sku"], example["sku"].encode("ascii"))
            for name in ("pcb_major", "pcb_minor", "mfg_year", "mfg_week", "key_id", "hw_flags"):
                self.assertEqual(fields[name], example[name], name)
        self.assertEqual(
            [e["hex"][:64] for e in contract["examples"]],
            [
                "48564143020020000101001b05004f48000000000000000000000000badd29c6",
                "48564143020020000101001b05004f480200000000000000000000002543122a",
            ],
        )

    def test_only_the_two_fitted_parts_have_a_flag(self):
        self.assertEqual(build_contract(SOURCES)["hw_flags"], {"rs485_transceiver": 1, "external_antenna": 3})
        page = build_doc(SOURCES)
        for bit in (0, 2, 4):
            self.assertIn(f"| {bit} | reserved |", page)

    def test_efuse_examples_hold_the_independent_vectors(self):
        efuse = build_contract(SOURCES)["efuse_identity"]
        self.assertEqual((efuse["magic"], efuse["schema"], efuse["format"]), ("0x5648", 3, "<HB2sBBBBBH"))
        hexes = [e["hex"] for e in efuse["examples"]]
        for vector in ("4856034f480101001b052c24", "4856034f480101021b054c4a"):
            self.assertIn(vector, hexes)

    def test_the_page_is_text(self):
        self.assertNotIn("\x00", build_doc(SOURCES))

    def test_unknown_member_type_is_an_error(self):
        broken = HEADER.replace("uint32_t hw_flags;", "float hw_flags;")
        self.assertNotEqual(broken, HEADER)
        with self.assertRaises(ContractError):
            build_contract(SOURCES._replace(factory_header=broken))

    def test_a_flag_the_efuse_identity_cannot_hold_is_an_error(self):
        broken = HEADER.replace("(1u << 3), // IPEX", "(1u << 8), // IPEX")
        self.assertNotEqual(broken, HEADER)
        with self.assertRaises(ContractError):
            build_contract(SOURCES._replace(factory_header=broken))

    def test_size_disagreement_is_an_error(self):
        broken = HEADER.replace("reserved[8]", "reserved[7]")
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
            ("#define FACTORY_STRUCT_VERSION 2u", "#define FACTORY_STRUCT_VERSION 3u"),
        ):
            broken = HEADER.replace(old, new)
            self.assertNotEqual(broken, HEADER)
            with self.assertRaises(ContractError):
                build_contract(SOURCES._replace(factory_header=broken))

    def test_pcb_revisions(self):
        self.assertEqual(build_contract(SOURCES)["pcb_revisions"], known_revisions())
        variants = SOURCES.board_variants
        line = ".rev = {1, 1}, "
        for broken in (
            variants.replace(line, ""),  # removed
            variants.replace(line, ".rev = {1, 0}, "),  # two blocks for one board
            variants.replace(line, ".rev = {1, 2}, "),  # no 1.1 for the eFuse example
            variants.replace(".led_pin = 13,", ""),  # a block without one of its lines
            variants.replace(".rx_inverted = true, ", ""),
        ):
            self.assertNotEqual(broken, variants)
            with self.assertRaises(ContractError):
                build_contract(SOURCES._replace(board_variants=broken))

    def test_committed_page_matches_the_sources(self):
        committed = (REPO_ROOT / DOC_REL).read_text(encoding="utf-8")
        self.assertEqual(committed, build_doc(SOURCES), "run: python toolchain/factory_contract.py --write")

    def test_byte_maps_are_contiguous_and_end_at_the_struct_size(self):
        contract, page = build_contract(SOURCES), build_doc(SOURCES)
        for title, fmt in (
            ("factory_data block", contract["format"]),
            ("hotspot password block", contract["ap_password"]["format"]),
            ("eFuse identity", contract["efuse_identity"]["format"]),
        ):
            section = page.split(f"## Byte map: {title}\n")[1].split("\n## ")[0]
            end = 0
            for first, last in re.findall(r"^\| (\d+)(?:-(\d+))? \|", section, re.MULTILINE):
                self.assertEqual(int(first), end, title)
                end = int(last or first) + 1
            self.assertEqual(end, struct.calcsize(fmt), title)

    def test_a_member_without_a_comment_is_an_error(self):
        for field, source, old in (
            ("factory_header", HEADER, "// Build week (ISO week, 1 to 53)"),
            ("efuse_header", EFUSE, "// CRC-16-CCITT of the bytes before it"),
        ):
            broken = source.replace(old, "")
            self.assertNotEqual(broken, source)
            with self.assertRaisesRegex(ContractError, "comment"):
                build_doc(SOURCES._replace(**{field: broken}))

    def test_a_new_version_needs_a_history_line(self):
        for field, source, old, new in (
            ("factory_header", HEADER, "#define FACTORY_STRUCT_VERSION 2u", "#define FACTORY_STRUCT_VERSION 3u"),
            ("efuse_header", EFUSE, "schema_ver{3};", "schema_ver{4};"),
        ):
            broken = source.replace(old, new)
            self.assertNotEqual(broken, source)
            with self.assertRaisesRegex(ContractError, "VERSION_HISTORY"):
                build_doc(SOURCES._replace(**{field: broken}))

    def test_changed_acceptance_rules_are_an_error(self):
        for field, source, old, new in (
            ("factory_header", HEADER, "block.body.mfg_year < 24", "block.body.mfg_year < 24 && block.body.key_id == 0"),
            ("factory_header", HEADER, "block.hdr.payload_len != FACTORY_PAYLOAD_LEN", "block.hdr.payload_len < 32"),
            ("descriptor", SOURCES.descriptor, "id.schema_ver == 3", "id.schema_ver >= 3"),
        ):
            broken = source.replace(old, new)
            self.assertNotEqual(broken, source)
            with self.assertRaises(ContractError):
                build_doc(SOURCES._replace(**{field: broken}))

    def test_the_contract_does_not_depend_on_the_comments_or_the_page(self):
        committed = (REPO_ROOT / CONTRACT_REL).read_text(encoding="utf-8")
        build_doc(SOURCES)
        bare = SOURCES._replace(
            factory_header=re.sub(r"//[^\n]*", "", HEADER),
            efuse_header=re.sub(r"//[^\n]*", "", EFUSE),
        )
        self.assertEqual(render(build_contract(bare)), committed)


if __name__ == "__main__":
    unittest.main()
