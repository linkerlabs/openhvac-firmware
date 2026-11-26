"""Consistency between yaml/board/*.yaml and the C++ variant table (board_variants.h).

Every firmware runs on every PCB revision: per-revision hardware lives in HARDWARE_VARIANTS.
The board YAML only names the build target (revision) and the frozen pins.
"""

import re
import sys
import unittest
from pathlib import Path

_THIS_DIR = Path(__file__).resolve().parent
_PROD = _THIS_DIR.parent if (_THIS_DIR.parent / "toolchain").exists() else _THIS_DIR.parent / "production"
if _PROD.exists() and str(_PROD) not in sys.path:
    sys.path.insert(0, str(_PROD))

from toolchain.config import (
    BOARD_DIR,
    REPO_ROOT,
    get_available_boards,
    load_board_profile,
)

VARIANTS_HEADER = REPO_ROOT / "components" / "openhvac_core" / "modules" / "hardware" / "board_variants.h"

# Pins that never change across revisions (compile-time macros, see AGENTS.md section 2)
FROZEN_PINS = {
    "hvac_tx_pin": 17,
    "hvac_rx_pin": 16,
    "status_led_pin": 2,
    "diag_tx_pin": 1,
    "diag_rx_pin": 3,
}


def parse_variants() -> dict:
    """Parse HARDWARE_VARIANTS entries into {"MAJOR.MINOR": {"adc_pin": int, "status_led_pin": int}}."""
    text = VARIANTS_HEADER.read_text(encoding="utf-8")
    start = text.index("HARDWARE_VARIANTS[]")
    body = text[start:]
    variants = {}
    for block in re.findall(r"\{\s*(\.rev_major\s*=.*?)\n  \}", body, flags=re.S):
        def field(name: str) -> int:
            m = re.search(rf"\.{name}\s*=\s*(-?\d+)", block)
            if not m:
                raise AssertionError(f"board_variants.h entry missing .{name}")
            return int(m.group(1))

        rev = f"{field('rev_major')}.{field('rev_minor')}"
        variants[rev] = {"adc_pin": field("adc_pin"), "status_led_pin": field("status_led_pin")}
    return variants


def pin_number(value: str) -> int:
    return int(re.sub(r"\D", "", str(value)))


class TestBoardVariantConsistency(unittest.TestCase):
    def test_variant_table_parses(self):
        variants = parse_variants()
        self.assertIn("1.0", variants)
        self.assertEqual(variants["1.0"]["adc_pin"], 33)
        self.assertIn("1.1", variants)
        self.assertEqual(variants["1.1"]["adc_pin"], 36)

    def test_every_board_revision_exists_in_variant_table(self):
        variants = parse_variants()
        boards = get_available_boards()
        self.assertTrue(boards)
        for board in boards:
            identity, _, _ = load_board_profile(board)
            self.assertIn(
                identity["board_rev"],
                variants,
                f"yaml/board/{board}.yaml declares revision {identity['board_rev']} "
                f"which is missing from HARDWARE_VARIANTS",
            )

    def test_board_frozen_pins_match(self):
        for board in get_available_boards():
            _, subs, _ = load_board_profile(board)
            for key, expected in FROZEN_PINS.items():
                self.assertIn(key, subs, f"{board}: missing frozen pin '{key}'")
                self.assertEqual(pin_number(subs[key]), expected, f"{board}: {key} must stay GPIO{expected}")

    def test_board_adc_pin_if_declared_matches_table(self):
        variants = parse_variants()
        for board in get_available_boards():
            identity, subs, _ = load_board_profile(board)
            if "buck_adc_pin" in subs:
                self.assertEqual(
                    pin_number(subs["buck_adc_pin"]),
                    variants[identity["board_rev"]]["adc_pin"],
                    f"{board}: buck_adc_pin disagrees with HARDWARE_VARIANTS",
                )

    def test_table_led_pin_is_frozen(self):
        for rev, entry in parse_variants().items():
            self.assertEqual(entry["status_led_pin"], FROZEN_PINS["status_led_pin"], f"Rev {rev}")

    def test_board_dir_has_boards(self):
        self.assertTrue(BOARD_DIR.is_dir())


if __name__ == "__main__":
    unittest.main()
