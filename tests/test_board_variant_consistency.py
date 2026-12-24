"""Checks of the board table (board_variants.h) and its consistency with yaml/board/*.yaml.

Every firmware runs on every board: per-board hardware lives in HARDWARE_VARIANTS.
The board YAML only names the build target (revision) and the frozen pins.
"""

import re
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from toolchain.config import (
    BOARD_DIR,
    REPO_ROOT,
    get_available_boards,
    load_board_profile,
)
from toolchain.factory_contract import (
    ContractError,
    board_revision,
    parse_boards,
)

VARIANTS_HEADER = REPO_ROOT / "components" / "openhvac_core" / "modules" / "hardware" / "board_variants.h"
BOARD_YAML_TEXT = (BOARD_DIR / "esp32_4mb.yaml").read_text(encoding="utf-8")

# Pins that never change across boards (compile-time macros, see AGENTS.md section 2)
FROZEN_PINS = {
    "hvac_tx_pin": 17,
    "hvac_rx_pin": 16,
    "diag_tx_pin": 1,
    "diag_rx_pin": 3,
}

CONSOLE_PINS = {1, 3}
FLASH_PINS = set(range(6, 12))
INPUT_ONLY_PINS = set(range(34, 40))
ADC1_PINS = set(range(32, 40))


def load_boards() -> list[dict]:
    return parse_boards(VARIANTS_HEADER.read_text(encoding="utf-8"))


def output_pins(board: dict) -> dict:
    pins = {name: board[name] for name in ("led_pin", "rs485_dir_pin", "rx_pullup_pin")}
    pins["bus.tx"] = board["bus"]["tx"]
    return {name: pin for name, pin in pins.items() if pin is not None}


def adc_pins(board: dict) -> dict:
    pins = {"rx_sense_pin": board["rx_sense_pin"]}
    pins["vin_sense"] = board["vin_sense"]["pin"]
    pins["rail_sense"] = board["rail_sense"]["pin"]
    return {name: pin for name, pin in pins.items() if pin is not None}


def all_pins(board: dict) -> list:
    pins = {**output_pins(board), **adc_pins(board), "bus.rx": board["bus"]["rx"]}
    return [pin for pin in pins.values() if pin is not None]


def pin_number(value: str) -> int:
    return int(re.sub(r"\D", "", str(value)))


class TestBoardTable(unittest.TestCase):
    def setUp(self):
        self.boards = load_boards()
        self.by_name = {(board_revision(b), b["rs485"]): b for b in self.boards}

    def test_the_listed_boards(self):
        self.assertEqual(list(self.by_name), [("1.0", False), ("1.1", False), ("1.1", True)])
        self.assertEqual({b["model"] for b in self.boards}, {"OH"})
        self.assertEqual({name: b["led_pin"] for name, b in self.by_name.items()},
                         {("1.0", False): 2, ("1.1", False): 13, ("1.1", True): 13})
        self.assertEqual([b["bus_supported"] for b in self.boards], [True, False, False])

    def test_no_pin_is_used_twice_on_a_board(self):
        for board in self.boards:
            pins = all_pins(board)
            self.assertEqual(len(pins), len(set(pins)), board["rev_name"])

    def test_no_console_or_flash_pin(self):
        for board in self.boards:
            self.assertFalse(set(all_pins(board)) & (CONSOLE_PINS | FLASH_PINS), board["rev_name"])

    def test_input_only_pins_are_never_outputs(self):
        for board in self.boards:
            self.assertFalse(set(output_pins(board).values()) & INPUT_ONLY_PINS, board["rev_name"])

    def test_analog_pins_are_on_adc1(self):
        for board in self.boards:
            for name, pin in adc_pins(board).items():
                self.assertIn(pin, ADC1_PINS, f"{board['rev_name']}: {name}")

    def test_every_sense_that_is_fitted_has_a_ratio_and_a_window(self):
        for board in self.boards:
            for name in ("vin_sense", "rail_sense"):
                sense = board[name]
                if sense["pin"] is not None:
                    self.assertGreater(sense["ratio"], 0, name)
                    self.assertLess(sense["min_v"], sense["max_v"], name)

    def test_two_blocks_for_one_board_are_refused(self):
        text = VARIANTS_HEADER.read_text(encoding="utf-8")
        broken = text.replace(".rs485 = true,", ".rs485 = false,")
        self.assertNotEqual(broken, text)
        with self.assertRaises(ContractError):
            parse_boards(broken)

    def test_every_board_revision_exists_in_the_table(self):
        revisions = {board_revision(b) for b in self.boards}
        boards = get_available_boards()
        self.assertTrue(boards)
        for board in boards:
            identity, _, _ = load_board_profile(board)
            self.assertIn(identity["board_rev"], revisions, f"yaml/board/{board}.yaml")

    def test_board_frozen_pins_match(self):
        for board in get_available_boards():
            _, subs, _ = load_board_profile(board)
            for key, expected in FROZEN_PINS.items():
                self.assertIn(key, subs, f"{board}: missing frozen pin '{key}'")
                self.assertEqual(pin_number(subs[key]), expected, f"{board}: {key} must stay GPIO{expected}")
        for board in self.boards:
            self.assertEqual((board["bus"]["rx"], board["bus"]["tx"]), (16, 17), board["rev_name"])

    def test_status_led_yaml_names_no_gpio(self):
        block = BOARD_YAML_TEXT.split("\nstatus_led:")[1]
        self.assertIn("openhvac_board_led: true", block)
        self.assertNotIn("number:", block)
        self.assertNotIn("GPIO", block)

    def test_board_dir_has_boards(self):
        self.assertTrue(BOARD_DIR.is_dir())


if __name__ == "__main__":
    unittest.main()
