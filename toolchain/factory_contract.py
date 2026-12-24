#!/usr/bin/env python3
"""
Generates contract/factory_data.json and docs/reference/identity_layout.md from the firmware sources (standard library only).

The sources are the truth: factory_data.h (the factory_data block), board_profile.h (the eFuse identity),
board_variants.h (the PCB revisions), boot_banner.cpp (the [OPENHVAC:BOOT] line), and setup_hotspot.cpp, composer.py and
common.yaml (the setup hotspot name).
The factory jig writes the first two, reads the boot line, prints the hotspot name on the label, and tests against the JSON.
The examples are computed here; the C++ tests check that the firmware accepts and prints exactly the same. The firmware never
verifies the signature: its definition is docs/indepth/device_authenticity_v2.md section 2, and the example is a fixed
known-answer vector made with a public test key.
The page shows the same layouts for a reader: byte maps, hardware flags, checks and worked examples. It also reads the field
comments of the headers, board_descriptor.cpp (acceptance rules) and partitions.csv. A layout version needs a line in
VERSION_HISTORY.
Without arguments the two committed files are only compared; --write regenerates both.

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
DESCRIPTOR_REL = Path("components/openhvac_core/modules/hardware/board_descriptor.cpp")
PARTITIONS_REL = Path("yaml/board/partitions.csv")
CONTRACT_REL = Path("contract/factory_data.json")
DOC_REL = Path("docs/reference/identity_layout.md")
# One line per layout version, ever. A version found in the headers without a line here is an error.
VERSION_HISTORY = {
    "factory_data block": {
        1: "No CRC; byte 10 held a hardware variant. Not accepted any more. "
           "Full contract: [`contract/history/factory_data_v1.json`](../../contract/history/factory_data_v1.json).",
        2: "Byte 10 is reserved, bytes 14-15 are the product model, bytes 28-31 hold a CRC-32.",
    },
    "Hotspot password block": {1: "First layout."},
    "eFuse identity": {
        1: "Byte 6 held a hardware variant. Never burned on a board, not accepted any more.",
        2: "Byte 6 held the hardware flags. Never burned on a board, not accepted any more.",
        3: "Starts with `HV`; the layout version and the product model come before the PCB revision.",
    },
}
BLOCK_STRUCT = "OpenHVACFactoryBlock"
FLAGS_ENUM = "OpenHVACHardwareFlags"
FLAG_PREFIX = "HW_FLAG_"
EFUSE_FLAG_BITS = 8  # the eFuse identity holds the flags in one byte
AP_STRUCT = "OpenHVACApPasswordBlock"
EFUSE_STRUCT = "SiliconIdentity"
EFUSE_CRC_INIT = 0xFFFF
EXAMPLE_YEAR, EXAMPLE_WEEK = 26, 50
# (pcb_major, pcb_minor, flags, mfg_year, mfg_week) of the eFuse examples
EFUSE_EXAMPLES = (
    (1, 0, ("external_antenna",), EXAMPLE_YEAR, EXAMPLE_WEEK),
    (1, 0, ("external_antenna", "rs485_transceiver"), EXAMPLE_YEAR, EXAMPLE_WEEK),
    (1, 1, ("external_antenna",), EXAMPLE_YEAR, EXAMPLE_WEEK),
    (1, 0, (), EXAMPLE_YEAR, EXAMPLE_WEEK),
    (1, 1, (), 27, 5),
    (1, 1, ("rs485_transceiver",), 27, 5),
)
# The same for the factory_data block examples (key_id 0, unsigned)
BLOCK_EXAMPLES = (
    (1, 1, (), 27, 5),
    (1, 1, ("rs485_transceiver",), 27, 5),
)
EXAMPLE_MODEL = "OH"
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
    "48564143020020000100001a2e004f4800000000000000000000000061c689db"
    "88f155937390"
)
TEST_SIGNATURE_HEX = (
    "3ec1aefa703f7586b83e64b3c3aa8f1f58bc03f20a44753e7a2ed611b8041a6c"
    "bda5ff0da7e34dc2e045ecf866e819d5c498137f7d0b2934bdd73a85e563040c"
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
    descriptor: str
    partitions: str


class Member(NamedTuple):
    name: str
    code: str  # struct format code
    ctype: str  # as declared, with the array length
    struct_name: str  # the struct that declares it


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
    """The Members of a packed struct, nested structs expanded in place."""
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
            out.append(Member(name, f"{count}s", f"{ctype}[{count}]", struct_name))
        elif ctype in SCALARS:
            out.append(Member(name, SCALARS[ctype], ctype, struct_name))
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
    fmt = "<" + "".join(member.code for member in members)
    asserted = int(_one(rf"static_assert\(\s*sizeof\({struct_name}\)\s*==\s*(\d+)", text, f"size assert of {struct_name}"))
    if struct.calcsize(fmt) != asserted:
        raise ContractError(f"{struct_name}: computed size {struct.calcsize(fmt)} differs from static_assert {asserted}")
    return fmt, [member.name for member in members]


def _models(text):
    """{name: two letter code} of the product models."""
    models = dict(re.findall(r'^#define\s+FACTORY_MODEL_(\w+)\s+"([A-Z0-9]{2})"', text, flags=re.MULTILINE))
    if EXAMPLE_MODEL not in models.values():
        raise ContractError(f"factory_data.h: no FACTORY_MODEL_ define with the code {EXAMPLE_MODEL}")
    return {name.lower(): code for name, code in models.items()}


def _image_families(text, models):
    """{hw_family of the image descriptor: model code}. Every family needs a model of the same name."""
    families = re.findall(r"\bIMAGE_FAMILY_(\w+)\s*=\s*(\d+)\s*;", text)
    if not families:
        raise ContractError("factory_data.h: no IMAGE_FAMILY_ constant")
    try:
        return {number: models[name.lower()] for name, number in families}
    except KeyError as ex:
        raise ContractError(f"factory_data.h: image family without the model {ex}") from ex


def _crc_offset(text, fmt, fields):
    """Bytes the factory block CRC covers: everything before the crc32 member."""
    covers = int(_define(text, "FACTORY_CRC_OFFSET"), 0)
    at = fields.index("crc32") if "crc32" in fields else -1
    codes = re.findall(r"\d*[a-zA-Z]", fmt)
    if at < 0 or struct.calcsize("<" + "".join(codes[:at])) != covers:
        raise ContractError(f"{BLOCK_STRUCT}: crc32 must be at byte FACTORY_CRC_OFFSET ({covers})")
    return covers


def _block(text, fmt, fields, major, minor, mask, year, week):
    """One unsigned block, as the jig writes it."""
    values = {
        "magic": int(_define(text, "FACTORY_MAGIC"), 0),
        "struct_version": int(_define(text, "FACTORY_STRUCT_VERSION"), 0),
        "payload_len": int(_define(text, "FACTORY_PAYLOAD_LEN"), 0),
        "pcb_major": major,
        "pcb_minor": minor,
        "reserved0": 0,
        "mfg_year": year,
        "mfg_week": week,
        "key_id": 0,
        "sku": EXAMPLE_MODEL.encode("ascii"),
        "hw_flags": mask,
        "reserved": b"",
        "crc32": 0,
        "signature": b"",
    }
    if set(values) != set(fields):
        raise ContractError(f"{BLOCK_STRUCT}: members changed, update the examples: {fields}")
    covers = _crc_offset(text, fmt, fields)
    values["crc32"] = binascii.crc32(struct.pack(fmt, *(values[name] for name in fields))[:covers])
    return values, struct.pack(fmt, *(values[name] for name in fields))


def _block_examples(text, fmt, fields, flags):
    examples = []
    for major, minor, names, year, week in BLOCK_EXAMPLES:
        values, block = _block(text, fmt, fields, major, minor, _mask(flags, names), year, week)
        shown = ("pcb_major", "pcb_minor", "mfg_year", "mfg_week", "key_id", "hw_flags")
        example = {name: values[name] for name in shown}
        examples.append({**example, "sku": EXAMPLE_MODEL, "crc32": f"0x{values['crc32']:08X}", "hex": block.hex()})
    return examples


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
    for major, minor, names, year, week in EFUSE_EXAMPLES:
        values = {
            "magic": int(magic, 0),
            "model": EXAMPLE_MODEL.encode("ascii"),
            "pcb_major": major,
            "pcb_minor": minor,
            "hw_flags": _mask(flags, names),
            "mfg_year": year,
            "mfg_week": week,
            "schema_ver": schema,
            "crc16": 0,
        }
        if set(values) != set(fields):
            raise ContractError(f"{EFUSE_STRUCT}: members changed, update the examples: {fields}")
        head = struct.pack(fmt, *(values[name] for name in fields))[:-2]
        values["crc16"] = binascii.crc_hqx(head, EFUSE_CRC_INIT)  # CRC-16-CCITT, polynomial 0x1021
        block = struct.pack(fmt, *(values[name] for name in fields))
        example = {name: values[name] for name in fields if name not in ("magic", "schema_ver", "crc16")}
        example["model"] = EXAMPLE_MODEL
        examples.append({**example, "hex": block.hex()})
    return {
        "block": "BLK3",
        "offset": 0,
        "magic": magic,
        "schema": schema,
        "format": fmt,
        "fields": fields,
        "hw_flags_bits": EFUSE_FLAG_BITS,
        "crc16": {
            "algorithm": "CRC-16-CCITT, not reflected, no final xor; stored little-endian",
            "polynomial": "0x1021",
            "init": f"0x{EFUSE_CRC_INIT:04X}",
            "covers_bytes": struct.calcsize(fmt) - 2,
        },
        "examples": examples,
    }


def _boot_line(banner_text, flags, efuse):
    """The cold boot line the jig parses: its printf format, and lines rendered from it."""
    fmt = _one(r'"(\[OPENHVAC:BOOT\] [^"\n]*?)(?:\\r\\n)+"', banner_text, "[OPENHVAC:BOOT] format string")
    burned = next(
        e for e in efuse["examples"]
        if e["hw_flags"] == _mask(flags, ("external_antenna", "rs485_transceiver")) and e["mfg_year"] == EXAMPLE_YEAR
    )
    burned_crc = int.from_bytes(bytes.fromhex(burned["hex"])[-2:], "little")
    examples = []
    for source, mask, crc in (
        ("efuse", burned["hw_flags"], burned_crc),
        ("factory_data", _mask(flags, ("external_antenna",)), 0),
    ):
        values = {
            "mac": ("AA:BB:CC:DD:EE:FF",),
            "rev": (1, 0),
            "batch": (f"20{EXAMPLE_YEAR}-W{EXAMPLE_WEEK}",),
            "efuse_crc": (crc,),
            "signed": (1,),
            "reset": ("POWER_ON (Cold Boot)",),
            "slot": ("ota_0",),
            "sha": ("00000000",),
            "flash_kb": (4096,),
            "hw": (mask,),
            "model": tuple(EXAMPLE_MODEL),
        }
        fields = re.findall(r"(\w+)=", fmt)  # every key of the line, the fixed `variant=0` included
        printed = re.findall(r"(\w+)=(?=\S*%)", fmt)
        if set(printed) != set(values) or set(fields) - set(printed) != {"variant"}:
            raise ContractError(f"[OPENHVAC:BOOT]: fields changed, update the examples: {fields}")
        try:
            line = fmt % tuple(v for name in printed for v in values[name])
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


# The lines of one board block in board_variants.h, in order. A tuple names the members of a nested struct.
BOARD_FIELDS = {
    "model": None,
    "rev": None,
    "rs485": None,
    "rev_name": None,
    "hw_sku": None,
    "bus_supported": None,
    "led_pin": None,
    "bus": ("rx", "tx", "rx_inverted", "tx_inverted"),
    "rs485_dir_pin": None,
    "rx_pullup_pin": None,
    "rx_sense_pin": None,
    "vin_sense": ("pin", "ratio", "cal_mv", "min_v", "max_v"),
    "rail_sense": ("pin", "ratio", "cal_mv", "min_v", "max_v"),
}
_TOKEN = r'\s*("[^"\n]*"|[{}=,]|\.[A-Za-z_]\w*|[A-Za-z_]\w*|\d+(?:\.\d+)?f?)'


def _initialiser(tokens, at):
    """(value, next position). {.a = 1} is a dict, {1, 1} a list, NO_PIN is None."""
    token = tokens[at]
    if token != "{":
        if token in ("true", "false", "NO_PIN"):
            return {"true": True, "false": False, "NO_PIN": None}[token], at + 1
        if token.startswith('"'):
            return token[1:-1], at + 1
        if token[0].isdigit():
            return (float(token.rstrip("f")) if "." in token else int(token)), at + 1
        raise ContractError(f"board_variants.h: unexpected '{token}'")
    named, listed, at = {}, [], at + 1
    while tokens[at] != "}":
        if tokens[at].startswith("."):
            name = tokens[at][1:]
            if tokens[at + 1] != "=" or name in named:
                raise ContractError(f"board_variants.h: cannot parse .{name}")
            named[name], at = _initialiser(tokens, at + 2)
        else:
            value, at = _initialiser(tokens, at)
            listed.append(value)
        if tokens[at] == ",":
            at += 1
        elif tokens[at] != "}":
            raise ContractError(f"board_variants.h: expected ',' before '{tokens[at]}'")
    if named and listed:
        raise ContractError("board_variants.h: named and positional values are mixed")
    return (named or listed), at + 1


def parse_boards(text):
    """The boards of board_variants.h: one dict per block, with the keys of BOARD_FIELDS."""
    body = _one(r"HARDWARE_VARIANTS\[\]\s*=\s*(\{.*?\n\});", _strip_comments(text), "HARDWARE_VARIANTS table")
    tokens, at = [], 0
    while body[at:].strip():
        m = re.compile(_TOKEN).match(body, at)
        if not m:
            raise ContractError(f"board_variants.h: cannot parse '{body[at:].strip()[:30]}'")
        tokens.append(m.group(1))
        at = m.end()
    try:
        boards, end = _initialiser(tokens, 0)
    except IndexError as ex:
        raise ContractError("board_variants.h: unbalanced braces") from ex
    if end != len(tokens) or not isinstance(boards, list) or not boards:
        raise ContractError("board_variants.h: the table must be a list of board blocks")
    keys = set()
    for board in boards:
        if not isinstance(board, dict) or list(board) != list(BOARD_FIELDS):
            raise ContractError(f"board_variants.h: every board needs these lines, in order: {', '.join(BOARD_FIELDS)}")
        for name, members in BOARD_FIELDS.items():
            if members is None:
                continue
            value = board[name]
            # A sense the board does not have is written as {.pin = NO_PIN}.
            absent = value == {"pin": None}
            if not absent and (not isinstance(value, dict) or tuple(value) != members):
                raise ContractError(f"board_variants.h: .{name} needs {', '.join(members)}, in order")
        rev = board["rev"]
        if not (isinstance(rev, list) and len(rev) == 2 and all(isinstance(part, int) for part in rev)):
            raise ContractError("board_variants.h: .rev must be {major, minor}")
        key = (board["model"], tuple(rev), board["rs485"])
        if key in keys:
            raise ContractError(f"board_variants.h: two blocks for the board {key}")
        keys.add(key)
    return boards


def board_revision(board):
    return "{}.{}".format(*board["rev"])


def pcb_revisions(boards):
    """The PCB revisions with at least one board, in table order."""
    return list(dict.fromkeys(board_revision(board) for board in boards))


def _pcb_revisions(boards):
    revisions = pcb_revisions(boards)
    unknown = {f"{major}.{minor}" for major, minor, *_ in EFUSE_EXAMPLES + BLOCK_EXAMPLES} - set(revisions)
    if unknown:
        raise ContractError(f"an eFuse example uses the unknown PCB revision {', '.join(sorted(unknown))}")
    return revisions


def _hvac_bus(boards, revisions):
    """{revision: may a board of it use the HVAC bus (without the RS485 flag)}, from .bus_supported."""
    supported = {board_revision(b) for b in boards if b["bus_supported"] is True and not b["rs485"]}
    return {revision: revision in supported for revision in revisions}


def _pin(number, inverted=False):
    if number is None:
        return "-"
    return f"`IO{number}`, inverted" if inverted else f"`IO{number}`"


def _sense(sense):
    return "-" if sense["pin"] is None else f"`IO{sense['pin']}`, ratio {sense['ratio']:g}"


def _board_table(boards):
    header = ("Board", "Bus supported", "LED", "Bus RX", "Bus TX", "Direction", "RX pull-up", "RX level sense",
              "Input sense", "3.3 V rail sense")
    rows = [
        (
            f"{b['model']} {board_revision(b)} {'RS485' if b['rs485'] else 'UART'}",
            "yes" if b["bus_supported"] else "no",
            _pin(b["led_pin"]),
            _pin(b["bus"]["rx"], b["bus"]["rx_inverted"]),
            _pin(b["bus"]["tx"], b["bus"]["tx_inverted"]),
            _pin(b["rs485_dir_pin"]),
            _pin(b["rx_pullup_pin"]),
            _pin(b["rx_sense_pin"]),
            _sense(b["vin_sense"]),
            _sense(b["rail_sense"]),
        )
        for b in boards
    ]
    return _table(header, rows)


def _signature(text, fmt, fields):
    members = _members(text, BLOCK_STRUCT)
    name, code = members[-1].name, members[-1].code
    if (name, code) != ("signature", "64s"):
        raise ContractError(f"{BLOCK_STRUCT}: the last member must be the 64 byte signature")
    signed_len = struct.calcsize("<" + "".join(member.code for member in members[:-1]))
    if signed_len != int(_define(text, "FACTORY_PAYLOAD_LEN"), 0):
        raise ContractError(f"{BLOCK_STRUCT}: the signature must start at FACTORY_PAYLOAD_LEN")
    block = _block(text, fmt, fields, 1, 0, 0, 26, 46)[1][:signed_len]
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
    _, _, week_min, week_max, year_min = _factory_rules(text)
    boards = parse_boards(sources.board_variants)
    revisions = _pcb_revisions(boards)
    return {
        "partition": _one(r'PARTITION_NAME\s*=\s*"(\w+)"', text, "PARTITION_NAME"),
        "magic": _define(text, "FACTORY_MAGIC"),
        "struct_version": int(_define(text, "FACTORY_STRUCT_VERSION"), 0),
        "payload_len": int(_define(text, "FACTORY_PAYLOAD_LEN"), 0),
        "format": fmt,
        "fields": fields,
        "crc32": {
            "algorithm": "CRC-32 as Python zlib.crc32; stored little-endian",
            "covers_bytes": _crc_offset(text, fmt, fields),
        },
        "limits": {"mfg_week_min": week_min, "mfg_week_max": week_max, "mfg_year_min": year_min},
        "models": _models(text),
        "image_families": _image_families(text, _models(text)),
        "examples": _block_examples(text, fmt, fields, flags),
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
        "pcb_revisions": revisions,
        "pcb_revision_hvac_bus": _hvac_bus(boards, revisions),
        "signature": _signature(text, fmt, fields),
    }


def _field_comments(raw, struct_name):
    """{member: comment} of a packed struct, from the source with comments. A comment-only line continues the one above."""
    body = _one(rf"struct\s+__attribute__\(\(packed\)\)\s+{struct_name}\s*\{{(.*?)\n\}};", raw, f"packed struct {struct_name}")
    comments, last = {}, None
    for line in body.splitlines():
        code, _, comment = line.partition("//")
        code, comment = code.strip(), comment.strip()
        if code:
            m = re.match(r"\w+\s+(\w+)", code)
            last = m.group(1) if m else None
            if last and comment:
                comments[last] = comment
        elif comment and last in comments:
            comments[last] += " " + comment
        elif not comment:
            last = None
    return comments


def _byte_map(raw, struct_name):
    """[(offset, size, Member, comment)] of a packed struct, nested structs flattened."""
    rows, offset = [], 0
    for member in _members(_strip_comments(raw), struct_name):
        comment = _field_comments(raw, member.struct_name).get(member.name)
        if not comment:
            raise ContractError(f"{member.struct_name}.{member.name}: needs a // comment, the layout page prints it")
        size = struct.calcsize("<" + member.code)
        rows.append((offset, size, member, comment))
        offset += size
    return rows


def _flag_rows(raw):
    """[(bit, name, meaning)] of the hardware flags, reserved bits included."""
    body = _one(rf"enum\s+{FLAGS_ENUM}\s*:\s*uint32_t\s*\{{(.*?)\}};", raw, f"enum {FLAGS_ENUM}")
    rows = []
    for name, bit in _hw_flags(_strip_comments(raw)).items():
        found = re.findall(rf"{FLAG_PREFIX}{name.upper()}\s*=[^\n]*?//\s*([^\n]+)", body)
        if len(found) != 1:
            raise ContractError(f"{FLAGS_ENUM}: {FLAG_PREFIX}{name.upper()} needs a // comment, the layout page prints it")
        rows.append((bit, f"`{name}`", found[0].strip()))
    for bit, note in re.findall(r"//\s*Bit (\d+) is reserved\s*([^\n]*)", body):
        note = note.strip().strip("()")
        rows.append((int(bit), "reserved", note[:1].upper() + note[1:]))
    return sorted(rows)


def _factory_rules(text):
    """(payload_len, payload_len, week min, week max, year min) that is_factory_block_valid() accepts. Any other shape of the function is an error: the page would be wrong."""
    body = _one(r"bool is_factory_block_valid\([^)]*\)\s*\{(.*?)\n\}", text, "is_factory_block_valid()")
    conditions = [" ".join(c.split()) for c in re.findall(r"if \((.*?)\)\s*\{\s*return false;", body)]
    patterns = (
        r"block\.hdr\.magic != FACTORY_MAGIC",
        r"block\.hdr\.struct_version != FACTORY_STRUCT_VERSION",
        r"block\.hdr\.payload_len != FACTORY_PAYLOAD_LEN",
        r"factory_crc32\(reinterpret_cast<const uint8_t \*>\(&block\), FACTORY_CRC_OFFSET\) != block\.body\.crc32",
        r"block\.body\.mfg_week < (\d+) \|\| block\.body\.mfg_week > (\d+)",
        r"block\.body\.mfg_year < (\d+)",
    )
    matches = [re.fullmatch(p, c) for p, c in zip(patterns, conditions)]
    if len(conditions) != len(patterns) or not all(matches) or body.count("return") != len(patterns) + 1:
        raise ContractError("is_factory_block_valid() changed: update the acceptance rules of the layout page")
    payload = int(_define(text, "FACTORY_PAYLOAD_LEN"), 0)
    return (payload, payload, *(int(v) for m in matches for v in m.groups()))


def _check_efuse_rules(descriptor, schema):
    body = _one(r"bool is_efuse_identity_valid\([^)]*\)\s*\{(.*?)\n\}", descriptor, "is_efuse_identity_valid()")
    expected = (
        f"return id.magic == OPENHVAC_EFUSE_MAGIC && id.schema_ver == {schema} && calculate_identity_crc16(id) == id.crc16;"
    )
    if " ".join(body.split()) != expected:
        raise ContractError(f"is_efuse_identity_valid() does not accept exactly magic, schema {schema} and CRC-16")


def _partition(csv_text, name):
    rows = [[c.strip() for c in line.split(",")] for line in csv_text.splitlines() if not line.lstrip().startswith("#")]
    found = [row for row in rows if row[0] == name]
    if len(found) != 1 or len(found[0]) < 5:
        raise ContractError(f"partitions.csv: expected exactly one '{name}' row with offset and size")
    return int(found[0][3], 0), int(found[0][4], 0)


def _table(header, rows):
    lines = ["| " + " | ".join(header) + " |", "|" + " :--- |" * len(header)]
    lines += ["| " + " | ".join(str(cell).replace("|", "\\|") for cell in row) + " |" for row in rows]
    return "\n".join(lines)


def _span(offset, size):
    return str(offset) if size == 1 else f"{offset}-{offset + size - 1}"


def _magic(value, size=4):
    raw = int(value, 0).to_bytes(size, "little")
    return f'`{value}`, stored as `{raw.hex(" ").upper()}` ("{raw.decode("ascii")}")'


def _map_table(rows, fixed):
    """fixed: {member: the value the sources give it}, shown before the comment."""
    out = []
    for offset, size, member, comment in rows:
        meaning = f"{fixed[member.name]}. {comment}" if member.name in fixed else comment
        out.append((_span(offset, size), f"`{member.name}`", f"`{member.ctype}`", meaning))
    return _table(("Bytes", "Field", "Type", "Value or meaning"), out)


def _decode(member, raw, flags):
    if member.code.endswith("s"):
        if member.ctype.startswith("char"):
            return f'"{raw.decode("ascii")}"'
        return "all zero" if not any(raw) else "not zero"
    value = int.from_bytes(raw, "little")
    if member.name in ("magic", "crc16", "crc32"):
        return f"`0x{value:0{2 * len(raw)}X}`"
    if member.name == "hw_flags":
        names = [name for name, bit in flags.items() if value & (1 << bit)]
        return f"`0x{value:02X}`: {', '.join(f'`{n}`' for n in names) or 'none'}"
    return str(value)


def _example_table(rows, block, flags):
    out = []
    for offset, size, member, _ in rows:
        raw = block[offset : offset + size]
        if len(raw) == size:
            out.append((_span(offset, size), f"`{member.name}`", f"`{raw.hex(' ').upper()}`", _decode(member, raw, flags)))
    return _table(("Bytes", "Field", "Raw", "Decoded"), out)


def build_doc(sources):
    """The readable page: the current layouts, as Markdown."""
    text = _strip_comments(sources.factory_header)
    efuse_text = _strip_comments(sources.efuse_header)
    versions = {
        "factory_data block": int(_define(text, "FACTORY_STRUCT_VERSION"), 0),
        "Hotspot password block": int(_define(text, "FACTORY_AP_STRUCT_V1"), 0),
        "eFuse identity": int(_one(r"\bschema_ver\s*\{(\d+)\}", efuse_text, "schema_ver default")),
    }
    for layout, version in versions.items():
        if version not in VERSION_HISTORY[layout]:
            raise ContractError(f"{layout}: version {version} has no line in VERSION_HISTORY")
    block_version, ap_version, efuse_version = versions.values()

    contract = build_contract(sources)
    ap, efuse, signature = contract["ap_password"], contract["efuse_identity"], contract["signature"]
    flags = contract["hw_flags"]
    payload_min, payload_max, week_min, week_max, year_min = _factory_rules(text)
    _check_efuse_rules(_strip_comments(sources.descriptor), efuse_version)
    offset, size = _partition(sources.partitions, contract["partition"])

    block_map = _byte_map(sources.factory_header, BLOCK_STRUCT)
    ap_map = _byte_map(sources.factory_header, AP_STRUCT)
    efuse_map = _byte_map(sources.efuse_header, EFUSE_STRUCT)
    block_len, ap_len, efuse_len = (struct.calcsize(f) for f in (contract["format"], ap["format"], efuse["format"]))
    signed_len = block_map[-1][0]
    ap_crc_len = ap_map[-1][0]
    ap_offset = ap["offset"]
    crc = efuse["crc16"]
    partition = f"`{contract['partition']}` partition (`0x{offset:X}`, {size // 1024} KB)"
    ap_min, ap_max = (int(_define(text, n), 0) for n in ("FACTORY_AP_PSK_MIN", "FACTORY_AP_PSK_FIELD"))

    version_rows = (
        (
            "factory_data block",
            block_version,
            f"{partition}, bytes {_span(0, block_len)}",
            f"{block_len} bytes",
            "CRC-32. Ed25519 signature, not checked by the firmware",
            "Factory (signed), or `build.py --factory-data` for a self-built board (unsigned)",
        ),
        (
            "Hotspot password block",
            ap_version,
            f"Same partition, bytes {_span(ap_offset, ap_len)}",
            f"{ap_len} bytes",
            "CRC-32",
            "Factory only; optional",
        ),
        (
            "eFuse identity",
            efuse_version,
            f"eFuse {efuse['block']}, bytes {_span(efuse['offset'], efuse_len)}",
            f"{efuse_len} bytes",
            "CRC-16",
            "Factory, once (eFuse bits cannot be erased); optional",
        ),
    )
    history = [(layout, v, note) for layout, notes in VERSION_HISTORY.items() for v, note in sorted(notes.items())]

    block_fixed = {
        "magic": _magic(contract["magic"]),
        "struct_version": f"`{block_version}`",
        "payload_len": f"Exactly `{signed_len}`",
    }
    ap_fixed = {"magic": _magic(ap["magic"]), "struct_version": f"`{ap_version}`"}
    efuse_fixed = {"magic": _magic(efuse["magic"], 2), "schema_ver": f"`{efuse_version}`"}

    example = signature["example"]
    block_hex = bytes.fromhex(example["block_hex"])
    rs485 = 1 << flags["rs485_transceiver"]
    burned = next(e for e in efuse["examples"] if e["hw_flags"] & rs485 and e["mfg_year"] == EXAMPLE_YEAR)
    crc32 = contract["crc32"]
    models = ", ".join(f"`{code}` ({name})" for name, code in contract["models"].items())
    parts = {"prefix": f'`"{signature["prefix"]}"`', "mac": "MAC"}
    message = " then ".join(parts.get(p, f"`{p}`") for p in signature["message"])

    sections = [
        "# Identity layouts: factory_data and eFuse",
        "This page is generated by `toolchain/factory_contract.py`. Do not edit it by hand: change the sources and run\n"
        "`python toolchain/factory_contract.py --write`.",
        "The firmware only reads these layouts. All numbers of more than one byte are little-endian.",
        "## Versions",
        _table(("Layout", "Version", "Where", "Size", "Integrity check", "Written by"), version_rows),
        "### Version history",
        _table(("Layout", "Version", "Change"), history),
        "## Byte map: factory_data block",
        f"`{BLOCK_STRUCT}`, at the start of the partition.",
        _map_table(block_map, block_fixed),
        "## Byte map: hotspot password block",
        f"`{AP_STRUCT}`. Offsets are from the start of the block; in the partition add {ap_offset}.",
        _map_table(ap_map, ap_fixed),
        "## Byte map: eFuse identity",
        f"`{EFUSE_STRUCT}`, eFuse {efuse['block']} from byte {efuse['offset']}.",
        _map_table(efuse_map, efuse_fixed),
        "## Hardware flags",
        "Only optional fitted parts have a flag. The `factory_data` block and the eFuse identity use the same bit numbers.\n"
        f"The eFuse holds bits 0-{EFUSE_FLAG_BITS - 1} only. Those bits are hardware the firmware must understand; higher bits are\n"
        "information only.",
        _table(("Bit", "Name", "Meaning"), _flag_rows(sources.factory_header)),
        "## Product models",
        f"Two ASCII letters: {models}. `OT` is reserved for OpenTherm; nothing is built for it. A model has its own\n"
        "revisions and flags.\n\nAn image names its model in the `hw_family` byte of its descriptor: "
        + ", ".join(f"{family} = `{code}`" for family, code in contract["image_families"].items())
        + ". An update over Wi-Fi for another\nmodel than the board's is refused.",
        "## What each check covers",
        "\n".join(
            (
                f"- **`factory_data` block, CRC-32** (as `zlib.crc32`): bytes {_span(0, crc32['covers_bytes'])}. Reserved bytes are\n"
                "  written as zero; a nonzero reserved byte with a correct CRC is accepted.",
                f"- **Hotspot password block, CRC-32** (as `zlib.crc32`): bytes {_span(0, ap_crc_len)} of that block. The firmware\n"
                f"  uses the password only when magic, version, length ({ap_min} to {ap_max}), CRC and characters (printable ASCII,\n"
                "  then NUL) are all right. Otherwise the setup hotspot stays open.",
                f"- **eFuse identity, CRC-16-CCITT** (init `{crc['init']}`, polynomial `{crc['polynomial']}`): bytes "
                f"{_span(0, crc['covers_bytes'])}.",
                f"- **Signature, {signature['algorithm']}:** the signed message is {message}\n"
                f"  ({signature['message_len']} bytes). MAC: {signature['mac']}. `{signature['key_id_field']}` selects the public "
                "key. The signature does not cover\n  the hotspot password block.",
                "- **The firmware does not verify the signature.** It only\n"
                "  reports `signed` when any signature byte is not zero. Home Assistant does the verification\n"
                "  ([device authenticity](../indepth/device_authenticity_v2.md)).",
            )
        ),
        "## Which source wins",
        "At boot the firmware reads both.",
        "\n".join(
            (
                f"1. **A valid eFuse identity wins** for the model, PCB revision, hardware flags 0-{EFUSE_FLAG_BITS - 1} and build date. Valid\n"
                f"   means: magic, layout version {efuse_version} and CRC-16 all match. No value range is checked.",
                "2. **Else a valid `factory_data` block is used.** Valid means: magic, `struct_version` "
                f"{block_version}, `payload_len` {payload_min}, CRC-32,\n"
                f"   `mfg_week` {week_min} to {week_max} and `mfg_year` {year_min} or higher. Nothing else is checked.",
                "3. **Without either, the board stops at boot:** Wi-Fi and the HVAC library do not start.",
            )
        ),
        f"`key_id`, the signature and hardware flags {EFUSE_FLAG_BITS}-31 always come from a valid `factory_data` block, also when the\n"
        f"eFuse wins. When both are valid and the model, the revision or flags 0-{EFUSE_FLAG_BITS - 1} differ, the firmware uses the eFuse\n"
        "values and reports the difference.",
        "## Which board may use the HVAC bus",
        "Only a board that is known in full: a model the firmware knows, a revision marked below, no flag in bits 0-7 other\n"
        "than `external_antenna`, and no difference between eFuse and `factory_data`. Every other board stays online without\n"
        "the bus ([hardware and factory](../07-hardware-and-factory.md#which-board-may-use-the-bus)).",
        "## PCB revisions known to the firmware",
        _table(
            ("Revision", "HVAC bus"),
            [(f"`{r}`", "supported" if on else "not supported yet") for r, on in contract["pcb_revision_hvac_bus"].items()],
        ),
        "A board with another revision stays online without the bus and reports it. A profile does not mean that the board\n"
        "exists: see [hardware](hardware.md).",
        "## Boards",
        "From [`board_variants.h`](../../components/openhvac_core/modules/hardware/board_variants.h). A board is found by\n"
        "model, PCB revision and the `rs485_transceiver` flag. The LED pin is used on every listed board; the other pins only\n"
        "when the bus is supported.",
        _board_table(parse_boards(sources.board_variants)),
        "## Worked examples",
        "Both come from [`contract/factory_data.json`](../../contract/factory_data.json), which has the full examples.",
        "### factory_data block: the signed part of the signature example",
        f"Bytes {_span(0, len(block_hex))}. The {block_len - signed_len} byte signature follows them on flash.",
        _example_table(block_map, block_hex, flags),
        "### eFuse identity: RS485 transceiver fitted",
        f"`{bytes.fromhex(burned['hex']).hex(' ').upper()}`",
        _example_table(efuse_map, bytes.fromhex(burned["hex"]), flags),
    ]
    return "\n\n".join(sections) + "\n"


def read_sources(root):
    rels = (
        HEADER_REL,
        EFUSE_HEADER_REL,
        VARIANTS_HEADER_REL,
        BANNER_REL,
        HOTSPOT_REL,
        COMPOSER_REL,
        COMMON_YAML_REL,
        DESCRIPTOR_REL,
        PARTITIONS_REL,
    )
    return Sources(*((root / rel).read_text(encoding="utf-8") for rel in rels))


def render(contract):
    return json.dumps(contract, indent=2) + "\n"


def main(argv=None):
    parser = argparse.ArgumentParser(description="Check or write contract/factory_data.json and docs/reference/identity_layout.md")
    parser.add_argument("--write", action="store_true", help="regenerate both files instead of comparing them")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1], help="firmware repository root")
    parser.add_argument("--out", type=Path, help="contract path (default: <root>/contract/factory_data.json)")
    parser.add_argument("--doc-out", type=Path, help="page path (default: <root>/docs/reference/identity_layout.md)")
    args = parser.parse_args(argv)
    try:
        sources = read_sources(args.root)
        files = (
            (args.out or args.root / CONTRACT_REL, render(build_contract(sources))),
            (args.doc_out or args.root / DOC_REL, build_doc(sources)),
        )
    except (ContractError, OSError) as ex:
        print(f"factory contract: {ex}", file=sys.stderr)
        return 2
    status = 0
    for out, expected in files:
        if args.write:
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_text(expected, encoding="utf-8", newline="\n")
            print(f"factory contract: wrote {out}")
        elif not out.is_file() or out.read_text(encoding="utf-8") != expected:
            print(f"factory contract: {out} is out of date; run with --write", file=sys.stderr)
            status = 1
        else:
            print(f"factory contract: {out} is up to date")
    return status


if __name__ == "__main__":
    sys.exit(main())
