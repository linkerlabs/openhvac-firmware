"""
Unsigned factory_data sector for a self-built (DIY) board, standard library only.

Layout, magic and flag bits come from contract/factory_data.json (generated from factory_data.h), known PCB revisions
from board_variants.h and the named variants from data/hardware_variants.json. Nothing here signs: signing is the
factory jig's job, and a board with this block reports its identity as `unsigned`.
"""

from __future__ import annotations

import datetime
import json
import re
import struct
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
CONTRACT_PATH = REPO_ROOT / "contract" / "factory_data.json"
VARIANTS_PATH = REPO_ROOT / "data" / "hardware_variants.json"
BOARD_VARIANTS_PATH = REPO_ROOT / "components/openhvac_core/modules/hardware/board_variants.h"
# Deliberately not under dist/: release tooling uploads every .bin found there, and DIY blocks are never released.
OUTPUT_DIR = REPO_ROOT / "diy"

SECTOR_SIZE = 4096
SIGNATURE_LEN = 64
SKU = b"OH"


class FactoryDataError(ValueError):
    pass


def load_contract() -> dict:
    return json.loads(CONTRACT_PATH.read_text(encoding="utf-8"))


def load_variants() -> dict[str, dict]:
    return json.loads(VARIANTS_PATH.read_text(encoding="utf-8"))


def known_revisions() -> list[str]:
    """PCB revisions the firmware has a board profile for."""
    text = BOARD_VARIANTS_PATH.read_text(encoding="utf-8")
    found = re.findall(r"\.rev_major\s*=\s*(\d+),\s*\.rev_minor\s*=\s*(\d+),", text)
    return [f"{major}.{minor}" for major, minor in found]


def pack_block(pcb_rev: str, flags: list[str] | tuple[str, ...] = (), date: datetime.date | None = None) -> bytes:
    """The 96-byte block with an all-zero signature. The first 32 bytes are what the jig signs."""
    contract = load_contract()
    revisions = known_revisions()
    if pcb_rev not in revisions:
        raise FactoryDataError(f"unknown PCB revision '{pcb_rev}' (known: {', '.join(revisions)})")

    bits = contract["hw_flags"]
    mask = 0
    for flag in flags:
        if flag not in bits:
            raise FactoryDataError(f"unknown hardware flag '{flag}' (known: {', '.join(bits)})")
        mask |= 1 << bits[flag]

    year, week, _ = (date or datetime.date.today()).isocalendar()
    major, minor = (int(part) for part in pcb_rev.split("."))
    block_len = struct.calcsize(contract["format"])
    values = {
        "magic": int(contract["magic"], 16),
        "struct_version": contract["struct_version"],
        "payload_len": block_len - SIGNATURE_LEN,
        "pcb_major": major,
        "pcb_minor": minor,
        "hw_variant": 0,
        "mfg_year": year % 100,
        "mfg_week": week,
        "key_id": 0,
        "sku": SKU,
        "hw_flags": mask,
        "reserved": bytes(12),
        "signature": bytes(SIGNATURE_LEN),
    }
    return struct.pack(contract["format"], *(values[name] for name in contract["fields"]))


def write_sector(label: str, pcb_rev: str, flags: list[str], output_dir: Path = OUTPUT_DIR) -> Path:
    """Writes the block padded to one flash sector with 0xFF and returns the file."""
    block = pack_block(pcb_rev, flags)
    output_dir.mkdir(parents=True, exist_ok=True)
    path = output_dir / f"openhvac-diy-{label}.factory_data.bin"
    path.write_bytes(block + b"\xff" * (SECTOR_SIZE - len(block)))
    return path
