"""Unit tests for toolchain/recipes.py, the shared YAML subset parser and channels.json recipe output."""

import json
import tempfile
import unittest
from pathlib import Path

from toolchain.boards import parse_yaml_subset
from toolchain.channels import generate_channels_manifest
from toolchain.recipes import (
    RecipeError,
    load_brand_recipes,
    load_brand_uart_base,
    parse_recipe_file,
    validate_recipe_catalog,
)

VALID_RECIPE = """\
# comment
id: AS-12UW4RYDTV02            # trailing comment
name: Hisense AS-12UW4RYDTV02
models:
  - AS-12UW4RYDTV02
  - AS-09*
uart:
  inv_rx: true
  inv_tx: true
  # baud: 19200
verified: true
notes: Units with the AEH-W4 module
"""

MINIMAL_RECIPE = """\
models:
  - X1
uart:
  inv_rx: true
verified: false
"""


class RecipeTestBase(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.root = Path(self._tmp.name)
        self.recipes_dir = self.root / "recipes"
        self.brands_dir = self.root / "brands"
        self.brands_dir.mkdir()

    def write_recipe(self, brand: str, filename: str, text: str) -> Path:
        folder = self.recipes_dir / brand
        folder.mkdir(parents=True, exist_ok=True)
        path = folder / filename
        path.write_text(text, encoding="utf-8")
        return path

    def write_brand(self, brand: str, text: str) -> None:
        (self.brands_dir / f"{brand}.yaml").write_text(text, encoding="utf-8")


class TestYamlSubsetParser(unittest.TestCase):
    def test_scalars_lists_nested_and_comments(self):
        data = parse_yaml_subset(VALID_RECIPE)
        self.assertEqual(data["models"], ["AS-12UW4RYDTV02", "AS-09*"])
        self.assertEqual(data["uart"], {"inv_rx": True, "inv_tx": True})
        self.assertEqual(data["id"], "AS-12UW4RYDTV02")

    def test_rejects_unsupported_syntax(self):
        for bad in ("models: [a, b]\n", "a: 1\na: 2\n", "  a: 1\n", "a: 1\n\tb: 2\n"):
            with self.assertRaises(ValueError, msg=bad):
                parse_yaml_subset(bad)


class TestRecipeFiles(RecipeTestBase):
    def test_valid_recipe_parses(self):
        recipe = parse_recipe_file(self.write_recipe("hisense", "AS-12UW4RYDTV02.yaml", VALID_RECIPE))
        self.assertEqual(recipe["models"], ["AS-12UW4RYDTV02", "AS-09*"])
        self.assertEqual(recipe["uart"], {"inv_rx": True, "inv_tx": True})
        self.assertIs(recipe["verified"], True)
        self.assertEqual(recipe["notes"], "Units with the AEH-W4 module")

    def test_verified_defaults_to_false(self):
        path = self.write_recipe("hisense", "AS-2.yaml", "models:\n  - AS-2\nuart:\n  inv_rx: true\n")
        self.assertIs(parse_recipe_file(path)["verified"], False)

    def test_id_defaults_to_file_stem_and_name_to_id(self):
        recipe = parse_recipe_file(self.write_recipe("hisense", "SHORT-1.yaml", MINIMAL_RECIPE))
        self.assertEqual(recipe["id"], "SHORT-1")
        self.assertEqual(recipe["name"], "SHORT-1")
        self.assertEqual(recipe["notes"], "")

    def assert_rejected(self, text: str, fragment: str, filename: str = "R1.yaml"):
        path = self.write_recipe("hisense", filename, text)
        with self.assertRaises(RecipeError) as ctx:
            parse_recipe_file(path)
        self.assertIn(fragment, str(ctx.exception))
        self.assertIn(filename, str(ctx.exception))

    def test_id_too_long(self):
        self.assert_rejected("id: " + "A" * 20 + "\n" + MINIMAL_RECIPE, "id")

    def test_id_bad_characters(self):
        self.assert_rejected("id: bad id!\n" + MINIMAL_RECIPE, "id")
        self.assert_rejected("id: _lead\n" + MINIMAL_RECIPE, "id")

    def test_empty_uart(self):
        self.assert_rejected("models:\n  - X\nuart:\nverified: true\n", "uart")

    def test_unknown_uart_key(self):
        self.assert_rejected("models:\n  - X\nuart:\n  flow: 1\nverified: true\n", "uart key 'flow'")

    def test_poll_ms_rejected(self):
        self.assert_rejected("models:\n  - X\nuart:\n  poll_ms: 100\nverified: true\n", "poll_ms")

    def test_bad_baud(self):
        self.assert_rejected("models:\n  - X\nuart:\n  baud: 1234\nverified: true\n", "baud")

    def test_bad_parity(self):
        self.assert_rejected("models:\n  - X\nuart:\n  parity: mark\nverified: true\n", "parity")

    def test_bad_stop_bits_and_flags(self):
        self.assert_rejected("models:\n  - X\nuart:\n  stop_bits: 3\nverified: true\n", "stop_bits")
        self.assert_rejected("models:\n  - X\nuart:\n  inv_rx: 1\nverified: true\n", "inv_rx")

    def test_missing_models_and_unknown_field(self):
        self.assert_rejected("uart:\n  inv_rx: true\nverified: true\n", "models")
        self.assert_rejected(MINIMAL_RECIPE + "color: red\n", "unknown field 'color'")

    def test_duplicate_id_in_brand(self):
        self.write_recipe("hisense", "A.yaml", "id: SAME\n" + MINIMAL_RECIPE)
        self.write_recipe("hisense", "B.yaml", "id: SAME\n" + MINIMAL_RECIPE)
        with self.assertRaises(RecipeError) as ctx:
            load_brand_recipes("hisense", self.recipes_dir)
        self.assertIn("duplicate recipe id 'SAME'", str(ctx.exception))

    def test_same_id_in_different_brands_is_allowed(self):
        self.write_recipe("hisense", "A.yaml", MINIMAL_RECIPE)
        self.write_recipe("midea", "A.yaml", MINIMAL_RECIPE)
        catalog = validate_recipe_catalog(self.recipes_dir, ["hisense", "midea"])
        self.assertEqual(len(catalog["hisense"]), 1)
        self.assertEqual(len(catalog["midea"]), 1)

    def test_unknown_brand_folder(self):
        self.write_recipe("nonesuch", "A.yaml", MINIMAL_RECIPE)
        with self.assertRaises(RecipeError) as ctx:
            validate_recipe_catalog(self.recipes_dir, ["hisense"])
        self.assertIn("nonesuch", str(ctx.exception))

    def test_missing_recipes_dir_is_empty(self):
        self.assertEqual(validate_recipe_catalog(self.recipes_dir, ["hisense"]), {"hisense": []})


class TestUartBase(RecipeTestBase):
    def test_literal_block(self):
        self.write_brand("lit", "uart:\n  id: u\n  tx_pin: ${hvac_tx_pin}\n  baud_rate: 2400\n  parity: EVEN\n  stop_bits: 2\n  debug:\n    direction: BOTH\n")
        self.assertEqual(
            load_brand_uart_base("lit", self.brands_dir),
            {"baud": 2400, "parity": "even", "stop_bits": 2, "inv_rx": False, "inv_tx": False},
        )

    def test_substitution_block(self):
        self.write_brand(
            "sub",
            'substitutions:\n  hvac_baud_rate: "9600"\n  hvac_parity: ODD\n  hvac_stop_bits: 2\n\n'
            "uart:\n  id: u\n  baud_rate: ${hvac_baud_rate}\n  parity: ${hvac_parity}\n  stop_bits: ${hvac_stop_bits}\n",
        )
        base = load_brand_uart_base("sub", self.brands_dir)
        self.assertEqual((base["baud"], base["parity"], base["stop_bits"]), (9600, "odd", 2))

    def test_defaults_when_omitted(self):
        self.write_brand("dflt", "uart:\n  id: u\n  baud_rate: 9600\n")
        base = load_brand_uart_base("dflt", self.brands_dir)
        self.assertEqual((base["parity"], base["stop_bits"]), ("none", 1))

    def test_fail_fast(self):
        self.write_brand("noref", "substitutions:\n  a: 1\nuart:\n  baud_rate: ${hvac_baud_rate}\n")
        self.write_brand("badbaud", "uart:\n  baud_rate: 1234\n")
        self.write_brand("badpar", "uart:\n  baud_rate: 9600\n  parity: MARK\n")
        self.write_brand("nouart", "substitutions:\n  a: 1\n")
        self.write_brand("nobaud", "uart:\n  id: u\n")
        for brand in ("noref", "badbaud", "badpar", "nouart", "nobaud"):
            with self.assertRaises(RecipeError, msg=brand):
                load_brand_uart_base(brand, self.brands_dir)

    def test_real_brands_resolve(self):
        from toolchain.brands import get_available_brands

        for brand in get_available_brands():
            self.assertIn("baud", load_brand_uart_base(brand))


class TestChannelsRecipes(RecipeTestBase):
    def test_uart_and_recipes_for_every_brand_and_merge(self):
        from toolchain.brands import get_available_brands

        self.write_recipe("hisense", "AS-1.yaml", VALID_RECIPE)
        out = self.root / "channels.json"
        manifest = generate_channels_manifest(output_path=out, recipes_dir=self.recipes_dir)
        brands = get_available_brands()
        self.assertEqual(sorted(manifest["brands"]), sorted(brands))
        for brand in brands:
            entry = manifest["brands"][brand]
            self.assertEqual(set(entry["uart"]), {"baud", "parity", "stop_bits", "inv_rx", "inv_tx"})
            self.assertIsInstance(entry["recipes"], list)
        self.assertEqual(manifest["schema_version"], 1)
        self.assertEqual([r["id"] for r in manifest["brands"]["hisense"]["recipes"]], ["AS-12UW4RYDTV02"])
        self.assertEqual(manifest["brands"]["mitsubishi"]["recipes"], [])

        # Seed an unrelated release, then change one brand's recipes: others stay untouched
        doc = json.loads(out.read_text(encoding="utf-8"))
        before_mitsu = doc["brands"]["mitsubishi"]
        (self.recipes_dir / "hisense" / "AS-1.yaml").unlink()
        again = generate_channels_manifest(output_path=out, recipes_dir=self.recipes_dir)
        self.assertEqual(again["brands"]["hisense"]["recipes"], [])
        self.assertEqual(again["brands"]["mitsubishi"], before_mitsu)

    def test_invalid_recipe_fails_generation(self):
        self.write_recipe("hisense", "BAD.yaml", "models:\n  - X\nuart:\n  baud: 1\nverified: true\n")
        with self.assertRaises(RecipeError):
            generate_channels_manifest(output_path=self.root / "c.json", recipes_dir=self.recipes_dir)


if __name__ == "__main__":
    unittest.main()
