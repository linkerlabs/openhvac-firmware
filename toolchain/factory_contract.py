#!/usr/bin/env python3
"""
Generates contract/factory_data.json from factory_data.h (standard library only).

The header is the source of truth. Tools that write the factory_data block (the factory jig) read the JSON.
Without arguments the committed file is only compared; --write regenerates it.

Anything this parser does not understand is an error: a silently skipped member would publish a wrong layout.
"""

import argparse
import json
import re
import struct
import sys
from pathlib import Path

HEADER_REL = Path("components/openhvac_core/modules/hardware/factory_data.h")
CONTRACT_REL = Path("contract/factory_data.json")
BLOCK_STRUCT = "OpenHVACFactoryV1Block"
FLAGS_ENUM = "OpenHVACHardwareFlags"
FLAG_PREFIX = "HW_FLAG_"
EFUSE_FLAG_BITS = 8  # the eFuse identity holds the flags in one byte
AP_STRUCT = "OpenHVACApPasswordBlock"
SCALARS = {"uint8_t": "B", "uint16_t": "H", "uint32_t": "I"}
BYTE_TYPES = ("uint8_t", "char")


class ContractError(Exception):
    pass


def _strip_comments(text):
    return re.sub(r"//[^\n]*|/\*.*?\*/", "", text, flags=re.DOTALL)


def _one(pattern, text, what):
    found = re.findall(pattern, text, flags=re.DOTALL)
    if len(found) != 1:
        raise ContractError(f"expected exactly one {what}, found {len(found)}")
    return found[0]


def _define(text, name):
    return _one(rf"#define\s+{name}\s+(0x[0-9A-Fa-f]+|\d+)u?\b", text, f"#define {name}")


def _members(text, struct_name):
    """[(field_name, struct_code)] of a packed struct, nested structs expanded in place."""
    body = _one(rf"struct\s+__attribute__\(\(packed\)\)\s+{struct_name}\s*\{{(.*?)\}};", text, f"packed struct {struct_name}")
    out = []
    for statement in filter(None, (s.strip() for s in body.split(";"))):
        m = re.fullmatch(r"(\w+)\s+(\w+)(?:\s*\[\s*(\w+)\s*\])?", statement)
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


def build_contract(header_text):
    text = _strip_comments(header_text)
    fmt, fields = _layout(text, BLOCK_STRUCT)
    ap_fmt, ap_fields = _layout(text, AP_STRUCT)
    return {
        "partition": _one(r'PARTITION_NAME\s*=\s*"(\w+)"', text, "PARTITION_NAME"),
        "magic": _define(text, "FACTORY_MAGIC"),
        "struct_version": int(_define(text, "FACTORY_STRUCT_V1"), 0),
        "format": fmt,
        "fields": fields,
        "hw_flags": _hw_flags(text),
        "ap_password": {
            "offset": int(_define(text, "FACTORY_AP_OFFSET"), 0),
            "magic": _define(text, "FACTORY_AP_MAGIC"),
            "struct_version": int(_define(text, "FACTORY_AP_STRUCT_V1"), 0),
            "format": ap_fmt,
            "fields": ap_fields,
        },
    }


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
        expected = render(build_contract((args.root / HEADER_REL).read_text(encoding="utf-8")))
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
