#!/usr/bin/env python3
"""
Generates contract/factory_data.json from the firmware sources (standard library only).

The sources are the truth: factory_data.h (the factory_data block), board_profile.h (the eFuse identity),
board_variants.h (the PCB revisions), boot_banner.cpp (the [OPENHVAC:BOOT] line), and setup_hotspot.cpp, composer.py and
common.yaml (the setup hotspot name).
The factory jig writes the first two, reads the boot line, prints the hotspot name on the label, and tests against the JSON.
The examples are computed here; the C++ tests check that the firmware accepts and prints exactly the same. The firmware never
verifies the signature: its definition is docs/indepth/device_authenticity_v2.md section 2, and the example is a fixed
known-answer vector made with a public test key.
Without arguments the committed file is only compared; --write regenerates it.

Anything this parser does not understand is an error: a silently skipped member would publish a wrong layout.
"""

import argparse
import binascii
import json
import re
import struct
import sys
from pathlib import Path
from typing import NamedTuple

HEADER_REL = Path("components/openhvac_core/modules/hardware/factory_data.h")
EFUSE_HEADER_REL = Path("components/openhvac_core/modules/hardware/board_profile.h")
VARIANTS_HEADER_REL = Path("components/openhvac_core/modules/hardware/board_variants.h")
BANNER_REL = Path("components/openhvac_core/modules/telemetry/boot_banner.cpp")
HOTSPOT_REL = Path("components/openhvac_core/modules/setup/setup_hotspot.cpp")
COMPOSER_REL = Path("toolchain/composer.py")
COMMON_YAML_REL = Path("yaml/services/common.yaml")
CONTRACT_REL = Path("contract/factory_data.json")
BLOCK_STRUCT = "OpenHVACFactoryV1Block"
FLAGS_ENUM = "OpenHVACHardwareFlags"
FLAG_PREFIX = "HW_FLAG_"
EFUSE_FLAG_BITS = 8  # the eFuse identity holds the flags in one byte
AP_STRUCT = "OpenHVACApPasswordBlock"
EFUSE_STRUCT = "SiliconIdentity"
EFUSE_CRC_INIT = 0xFFFF
# (pcb_major, pcb_minor, flags) of the eFuse examples, all built in 2026-W50
EFUSE_EXAMPLES = (
    (1, 0, ("external_antenna",)),
    (1, 0, ("external_antenna", "rs485_transceiver")),
    (1, 1, ("external_antenna",)),
    (1, 0, ()),
)
EXAMPLE_YEAR, EXAMPLE_WEEK = 26, 50
SSID_MAX = 32
SSID_WORD = " Setup"  # compose_setup_ap_ssid() puts the MAC suffix before this word
SSID_EXAMPLE_MACS = ("AA:BB:CC:DD:EE:FF", "24:0A:C4:92:C2:D4")
SCALARS = {"uint8_t": "B", "uint16_t": "H", "uint32_t": "I"}
BYTE_TYPES = ("uint8_t", "char")
SIGNATURE_PREFIX = b"OHVC-DEV-ID-MAC"
SIGNATURE_MAC = "88:F1:55:93:73:90"
# The private key is bytes 00..1F: a public TEST key, never a real one. stdlib has no Ed25519, so the signature is a
# constant, valid for exactly this message.
TEST_PRIVATE_KEY = bytes(range(32))
TEST_PUBLIC_KEY_HEX = "03a107bff3ce10be1d70dd18e74bc09967e4d6309ba50d5f1ddc8664125531b8"
TEST_SIGNED_MESSAGE_HEX = (
    "4f4856432d4445562d49442d4d4143"
    "48564143010020000100001a2e004f4800000000000000000000000000000000"
    "88f155937390"
)
TEST_SIGNATURE_HEX = (
    "4eee2cbc12609c83160d0a6fd5924020fc1843b6e77c89905cac61c3dc2484e6"
    "605272717189420930c56967babb8bb226fadb74e4937103526e92c91437a00e"
)


class ContractError(Exception):
    pass


class Sources(NamedTuple):
    """The texts the contract is generated from."""

    factory_header: str
    efuse_header: str
    board_variants: str
    banner: str
    hotspot: str
    composer: str
    common_yaml: str


def _strip_comments(text):
    return re.sub(r"//[^\n]*|/\*.*?\*/", "", text, flags=re.DOTALL)


def _one(pattern, text, what):
    found = re.findall(pattern, text, flags=re.DOTALL | re.MULTILINE)
    if len(found) != 1:
        raise ContractError(f"expected exactly one {what}, found {len(found)}")
    return found[0]


def _define(text, name):
    return _one(rf"#define\s+{name}\s+(0x[0-9A-Fa-f]+|\d+)u?\b", text, f"#define {name}")


def _members(text, struct_name):
    """[(field_name, struct_code)] of a packed struct, nested structs expanded in place."""
    body = _one(rf"struct\s+__attribute__\(\(packed\)\)\s+{struct_name}\s*\{{(.*?)\n\}};", text, f"packed struct {struct_name}")
    out = []
    for statement in filter(None, (s.strip() for s in body.split(";"))):
        m = re.fullmatch(r"(\w+)\s+(\w+)(?:\s*\[\s*(\w+)\s*\])?(?:\s*\{\w*\})?", statement)
        if not m:
            raise ContractError(f"{struct_name}: cannot parse member '{statement}'")
        ctype, name, count = m.groups()
        if count is not None and not count.isdigit():
            count = str(int(_define(text, count), 0))
        if count is not None:
            if ctype not in BYTE_TYPES:
                raise ContractError(f"{struct_name}.{name}: only byte arrays are supported, got {ctype}")
            out.append((name, f"{count}s"))
        elif ctype in SCALARS:
            out.append((name, SCALARS[ctype]))
        elif ctype.startswith("OpenHVAC"):
            out.extend(_members(text, ctype))
        else:
            raise ContractError(f"{struct_name}.{name}: unsupported type {ctype}")
    return out


def _hw_flags(text):
    body = _one(rf"enum\s+{FLAGS_ENUM}\s*:\s*uint32_t\s*\{{(.*?)\}};", text, f"enum {FLAGS_ENUM}")
    flags = {}
    for entry in filter(None, (e.strip() for e in body.split(","))):
        if re.fullmatch(rf"{FLAG_PREFIX}NONE\s*=\s*0", entry):
            continue
        m = re.fullmatch(rf"{FLAG_PREFIX}(\w+)\s*=\s*\(\s*1u\s*<<\s*(\d+)\s*\)", entry)
        if not m:
            raise ContractError(f"{FLAGS_ENUM}: cannot parse entry '{entry}'")
        bit = int(m.group(2))
        if bit >= EFUSE_FLAG_BITS:
            raise ContractError(f"{FLAGS_ENUM}: {entry} is above bit {EFUSE_FLAG_BITS - 1}, which the eFuse identity cannot hold")
        flags[m.group(1).lower()] = bit
    return flags


def _layout(text, struct_name):
    """(struct format, member names) of a packed struct, checked against its static_assert size."""
    members = _members(text, struct_name)
    fmt = "<" + "".join(code for _, code in members)
    asserted = int(_one(rf"static_assert\(\s*sizeof\({struct_name}\)\s*==\s*(\d+)", text, f"size assert of {struct_name}"))
    if struct.calcsize(fmt) != asserted:
        raise ContractError(f"{struct_name}: computed size {struct.calcsize(fmt)} differs from static_assert {asserted}")
    return fmt, [name for name, _ in members]


def _mask(flags, names):
    try:
        return sum(1 << flags[name] for name in names)
    except KeyError as ex:
        raise ContractError(f"an example uses the unknown hardware flag {ex}") from ex


def _efuse_identity(text, flags):
    fmt, fields = _layout(text, EFUSE_STRUCT)
    if fields[-1] != "crc16":
        raise ContractError(f"{EFUSE_STRUCT}: crc16 must be the last member")
    magic = _define(text, "OPENHVAC_EFUSE_MAGIC")
    schema = int(_one(r"\bschema_ver\s*\{(\d+)\}", text, "schema_ver default"))
    examples = []
    for major, minor, names in EFUSE_EXAMPLES:
        values = {
            "magic": int(magic, 0),
            "pcb_major": major,
            "pcb_minor": minor,
            "hw_flags": _mask(flags, names),
            "mfg_year": EXAMPLE_YEAR,
            "mfg_week": EXAMPLE_WEEK,
            "schema_ver": schema,
            "crc16": 0,
        }
        if set(values) != set(fields):
            raise ContractError(f"{EFUSE_STRUCT}: members changed, update the examples: {fields}")
        head = struct.pack(fmt, *(values[name] for name in fields))[:-2]
        values["crc16"] = binascii.crc_hqx(head, EFUSE_CRC_INIT)  # CRC-16-CCITT, polynomial 0x1021
        block = struct.pack(fmt, *(values[name] for name in fields))
        example = {name: values[name] for name in fields if name not in ("magic", "schema_ver", "crc16")}
        examples.append({**example, "hex": block.hex()})
    return {
        "block": "BLK3",
        "offset": 0,
        "magic": magic,
        "schema": schema,
        "format": fmt,
        "fields": fields,
        "crc16": {"polynomial": "0x1021", "init": f"0x{EFUSE_CRC_INIT:04X}", "covers_bytes": struct.calcsize(fmt) - 2},
        "examples": examples,
    }


def _boot_line(banner_text, flags, efuse):
    """The cold boot line the jig parses: its printf format, and lines rendered from it."""
    fmt = _one(r'"(\[OPENHVAC:BOOT\] [^"\n]*?)(?:\\r\\n)+"', banner_text, "[OPENHVAC:BOOT] format string")
    burned = next(e for e in efuse["examples"] if e["hw_flags"] == _mask(flags, ("external_antenna", "rs485_transceiver")))
    burned_crc = int.from_bytes(bytes.fromhex(burned["hex"])[-2:], "little")
    examples = []
    for source, mask, crc in (
        ("efuse", burned["hw_flags"], burned_crc),
        ("factory_data", _mask(flags, ("external_antenna",)), 0),
    ):
        values = {
            "mac": ("AA:BB:CC:DD:EE:FF",),
            "rev": (1, 0),
            "variant": (0,),
            "batch": (f"20{EXAMPLE_YEAR}-W{EXAMPLE_WEEK}",),
            "efuse_crc": (crc,),
            "signed": (1,),
            "reset": ("POWER_ON (Cold Boot)",),
            "slot": ("ota_0",),
            "sha": ("00000000",),
            "flash_kb": (4096,),
            "hw": (mask,),
        }
        fields = re.findall(r"(\w+)=(?=\S*%)", fmt)
        if set(fields) != set(values):
            raise ContractError(f"[OPENHVAC:BOOT]: fields changed, update the examples: {fields}")
        try:
            line = fmt % tuple(v for name in fields for v in values[name])
        except (TypeError, ValueError) as ex:
            raise ContractError(f"[OPENHVAC:BOOT]: cannot render '{fmt}': {ex}") from ex
        examples.append({"identity": source, "efuse_crc": f"0x{crc:04X}", "hw_flags": mask, "line": line})
    return {"format": fmt, "fields": fields, "examples": examples}


def _setup_hotspot(sources):
    """The network name on the label, and the strings that prove in an image that the firmware uses name and password."""
    friendly = _one(r'^\s*friendly_name = "([^"]+)"', sources.composer, "friendly_name in composer.py")
    template = _one(r'^\s*ssid:\s*"(\$\{friendly_name\}[^"]*)"', sources.common_yaml, "hotspot ssid in common.yaml")
    base = template.replace("${friendly_name}", friendly)
    if not base.endswith(SSID_WORD):
        raise ContractError(f"the hotspot name '{base}' does not end in '{SSID_WORD}'")
    ssid_format = f"{base[:-len(SSID_WORD)]} <MAC6>{SSID_WORD}"
    examples = [{"mac": mac, "ssid": ssid_format.replace("<MAC6>", mac.replace(":", "")[-6:])} for mac in SSID_EXAMPLE_MACS]
    if any(len(e["ssid"]) > SSID_MAX for e in examples):
        raise ContractError(f"the hotspot name '{ssid_format}' is longer than {SSID_MAX} bytes")
    return {
        "ssid_base": base,
        "ssid_format": ssid_format,
        "image_markers": {
            "name": _one(r'"(Setup hotspot name: [^"]*)"', sources.hotspot, "hotspot name log line"),
            "password": _one(r'"(Setup hotspot: password from [^"]*)"', sources.hotspot, "hotspot password log line"),
        },
        "examples": examples,
    }


def _pcb_revisions(text):
    pairs = re.findall(r"\.rev_major\s*=\s*(\d+),\s*\.rev_minor\s*=\s*(\d+),", text)
    if not pairs or len(pairs) != len(re.findall(r"\.rev_major\b", text)):
        raise ContractError("board_variants.h: every .rev_major must be directly followed by .rev_minor")
    revisions = [f"{major}.{minor}" for major, minor in pairs]
    if len(set(revisions)) != len(revisions):
        raise ContractError(f"board_variants.h: duplicate PCB revision in {revisions}")
    unknown = {f"{major}.{minor}" for major, minor, _ in EFUSE_EXAMPLES} - set(revisions)
    if unknown:
        raise ContractError(f"an eFuse example uses the unknown PCB revision {', '.join(sorted(unknown))}")
    return revisions


def _signature(text, fmt):
    members = _members(text, BLOCK_STRUCT)
    name, code = members[-1]
    if (name, code) != ("signature", "64s"):
        raise ContractError(f"{BLOCK_STRUCT}: the last member must be the 64 byte signature")
    signed_len = struct.calcsize("<" + "".join(code for _, code in members[:-1]))
    values = {
        "magic": int(_define(text, "FACTORY_MAGIC"), 0),
        "struct_version": int(_define(text, "FACTORY_STRUCT_V1"), 0),
        "payload_len": signed_len,
        "pcb_major": 1,
        "pcb_minor": 0,
        "hw_variant": 0,
        "mfg_year": 26,
        "mfg_week": 46,
        "key_id": 0,
        "sku": b"OH",
        "hw_flags": 0,
        "reserved": b"",
        "signature": b"",
    }
    names = [name for name, _ in members]
    if set(values) != set(names):
        raise ContractError(f"{BLOCK_STRUCT}: members changed, update the signature example: {names}")
    block = struct.pack(fmt, *(values[name] for name in names))[:signed_len]
    mac = bytes.fromhex(SIGNATURE_MAC.replace(":", ""))
    message = SIGNATURE_PREFIX + block + mac
    if message.hex() != TEST_SIGNED_MESSAGE_HEX:
        raise ContractError("the signed message changed; sign the new one with the test key and update the constants")
    return {
        "algorithm": "Ed25519",
        "prefix": SIGNATURE_PREFIX.decode("ascii"),
        "message": ["prefix", f"block[0:{signed_len}]", "mac"],
        "message_len": len(message),
        "mac": "eFuse base MAC, 6 bytes in printed order",
        "key_id_field": "key_id",
        "example": {
            "mac": SIGNATURE_MAC,
            "block_hex": block.hex(),
            "message_hex": message.hex(),
            "test_private_key_hex": TEST_PRIVATE_KEY.hex(),
            "test_public_key_hex": TEST_PUBLIC_KEY_HEX,
            "signature_hex": TEST_SIGNATURE_HEX,
        },
    }


def build_contract(sources):
    text = _strip_comments(sources.factory_header)
    flags = _hw_flags(text)
    fmt, fields = _layout(text, BLOCK_STRUCT)
    ap_fmt, ap_fields = _layout(text, AP_STRUCT)
    efuse = _efuse_identity(_strip_comments(sources.efuse_header), flags)
    return {
        "partition": _one(r'PARTITION_NAME\s*=\s*"(\w+)"', text, "PARTITION_NAME"),
        "magic": _define(text, "FACTORY_MAGIC"),
        "struct_version": int(_define(text, "FACTORY_STRUCT_V1"), 0),
        "format": fmt,
        "fields": fields,
        "hw_flags": flags,
        "ap_password": {
            "offset": int(_define(text, "FACTORY_AP_OFFSET"), 0),
            "magic": _define(text, "FACTORY_AP_MAGIC"),
            "struct_version": int(_define(text, "FACTORY_AP_STRUCT_V1"), 0),
            "format": ap_fmt,
            "fields": ap_fields,
        },
        "efuse_identity": efuse,
        "boot_line": _boot_line(sources.banner, flags, efuse),
        "setup_hotspot": _setup_hotspot(sources),
        "pcb_revisions": _pcb_revisions(_strip_comments(sources.board_variants)),
        "signature": _signature(text, fmt),
    }


def read_sources(root):
    rels = (HEADER_REL, EFUSE_HEADER_REL, VARIANTS_HEADER_REL, BANNER_REL, HOTSPOT_REL, COMPOSER_REL, COMMON_YAML_REL)
    return Sources(*((root / rel).read_text(encoding="utf-8") for rel in rels))


def render(contract):
    return json.dumps(contract, indent=2) + "\n"


def main(argv=None):
    parser = argparse.ArgumentParser(description="Check or write contract/factory_data.json")
    parser.add_argument("--write", action="store_true", help="regenerate the file instead of comparing it")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1], help="firmware repository root")
    parser.add_argument("--out", type=Path, help="contract path (default: <root>/contract/factory_data.json)")
    args = parser.parse_args(argv)
    out = args.out or args.root / CONTRACT_REL
    try:
        expected = render(build_contract(read_sources(args.root)))
    except (ContractError, OSError) as ex:
        print(f"factory contract: {ex}", file=sys.stderr)
        return 2
    if args.write:
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(expected, encoding="utf-8", newline="\n")
        print(f"factory contract: wrote {out}")
        return 0
    if not out.is_file() or out.read_text(encoding="utf-8") != expected:
        print(f"factory contract: {out} is out of date; run with --write", file=sys.stderr)
        return 1
    print(f"factory contract: {out} is up to date")
    return 0


if __name__ == "__main__":
    sys.exit(main())
