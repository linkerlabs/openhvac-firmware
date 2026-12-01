"""
HVAC connection recipe catalogue.

A recipe is a model-specific, additive override of a brand firmware's compiled UART profile
(see ha-linkerlabs/docs/hvac-recipes.md). Recipes live in data/recipes/<brand>/<RECIPE_ID>.yaml and
are published to Home Assistant through channels.json (`uart` + `recipes` per brand).
All validation is fail-fast: any invalid file raises RecipeError naming the file and field.
"""

import re
from pathlib import Path
from typing import Any

from .boards import (
    extract_top_level_block,
    parse_yaml_scalar,
    parse_yaml_subset,
)
from .brands import (
    BRANDS_DIR,
    get_available_brands,
)

REPO_ROOT = Path(__file__).resolve().parent.parent
RECIPES_DIR = REPO_ROOT / "data" / "recipes"

# Mirrors ha-linkerlabs net/github/models.py and firmware is_valid_hvac_baud().
MAX_RECIPE_ID_LEN = 19
VALID_HVAC_BAUDS = (1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200)
PARITY_VALUES = ("none", "even", "odd")
STOP_BITS_VALUES = (1, 2)
UART_KEYS = ("baud", "parity", "stop_bits", "inv_rx", "inv_tx")
RECIPE_KEYS = ("id", "name", "models", "uart", "verified", "notes")
_RECIPE_ID_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._+-]*$")
_SUBST_REF_RE = re.compile(r"^\$\{(\w+)\}$")


class RecipeError(ValueError):
    """Raised when a recipe file or a brand UART block is invalid."""


# -----------------------------------------------------------------------------
# Compiled UART base (derived from yaml/brands/<brand>.yaml)
# -----------------------------------------------------------------------------
def _resolve_substitution(raw: Any, subs: dict[str, Any], where: str) -> Any:
    """Resolves a literal or a whole-value ${var} reference against the file's substitutions."""
    if not isinstance(raw, str):
        return raw
    match = _SUBST_REF_RE.match(raw.strip())
    if match:
        name = match.group(1)
        if name not in subs or subs[name] is None:
            raise RecipeError(f"{where}: substitution '${{{name}}}' is not defined in substitutions:")
        value = subs[name]
        if isinstance(value, str) and "$" in value:
            raise RecipeError(f"{where}: substitution '{name}' must be a literal value, got '{value}'")
        return value
    if "$" in raw:
        raise RecipeError(f"{where}: unsupported substitution expression '{raw}'")
    return raw


def _shallow_mapping(block: list[str]) -> list[str]:
    """Keeps only the direct children of a block (drops comments and deeper-nested lines)."""
    body = [ln for ln in block if ln.strip() and not ln.strip().startswith("#")]
    if not body:
        return []
    child_indent = min(len(ln) - len(ln.lstrip(" ")) for ln in body)
    return [ln[child_indent:] for ln in body if len(ln) - len(ln.lstrip(" ")) == child_indent]


def validate_uart_field(field: str, value: Any, where: str) -> Any:
    """Validates one UART field and returns its normalised value (parity lowercased)."""
    if field == "baud":
        if isinstance(value, bool) or not isinstance(value, int) or value not in VALID_HVAC_BAUDS:
            raise RecipeError(f"{where}: baud must be one of {list(VALID_HVAC_BAUDS)}, got {value!r}")
        return value
    if field == "parity":
        if not isinstance(value, str) or value.lower() not in PARITY_VALUES:
            raise RecipeError(f"{where}: parity must be one of {list(PARITY_VALUES)}, got {value!r}")
        return value.lower()
    if field == "stop_bits":
        if isinstance(value, bool) or not isinstance(value, int) or value not in STOP_BITS_VALUES:
            raise RecipeError(f"{where}: stop_bits must be 1 or 2, got {value!r}")
        return value
    if field in ("inv_rx", "inv_tx"):
        if not isinstance(value, bool):
            raise RecipeError(f"{where}: {field} must be true or false, got {value!r}")
        return value
    raise RecipeError(f"{where}: unknown uart key '{field}' (allowed: {list(UART_KEYS)})")


def load_brand_uart_base(brand: str, brands_dir: Path = BRANDS_DIR) -> dict[str, Any]:
    """
    Derives the compiled UART profile of a brand from its `uart:` block, resolving ${var}
    references against the same file's `substitutions:`. ESPHome defaults: parity NONE, stop_bits 1.
    """
    brand_file = brands_dir / f"{brand}.yaml"
    if not brand_file.exists():
        raise RecipeError(f"{brand_file}: brand file not found")
    text = brand_file.read_text(encoding="utf-8")
    name = brand_file.name

    uart_lines = _shallow_mapping(extract_top_level_block(text, "uart"))
    if not uart_lines:
        raise RecipeError(f"{name}: no 'uart:' block found")
    try:
        uart = parse_yaml_subset("\n".join(uart_lines), f"{name} uart")
        subs = parse_yaml_subset("\n".join(_shallow_mapping(extract_top_level_block(text, "substitutions"))), f"{name} substitutions")
    except ValueError as exc:
        raise RecipeError(str(exc)) from exc

    if uart.get("baud_rate") is None:
        raise RecipeError(f"{name}: uart.baud_rate is missing")
    resolved: dict[str, Any] = {}
    for key in ("baud_rate", "parity", "stop_bits"):
        if key in uart:
            resolved[key] = _resolve_substitution(uart[key], subs, f"{name}: uart.{key}")
            if isinstance(resolved[key], str):
                resolved[key] = parse_yaml_scalar(resolved[key])
    return {
        "baud": validate_uart_field("baud", resolved["baud_rate"], f"{name}: uart.baud_rate"),
        "parity": validate_uart_field("parity", resolved.get("parity", "NONE"), f"{name}: uart.parity"),
        "stop_bits": validate_uart_field("stop_bits", resolved.get("stop_bits", 1), f"{name}: uart.stop_bits"),
        "inv_rx": False,
        "inv_tx": False,
    }


# -----------------------------------------------------------------------------
# Recipe files
# -----------------------------------------------------------------------------
def _require_str(value: Any, where: str) -> str:
    if not isinstance(value, str) or not value.strip():
        raise RecipeError(f"{where}: must be a non-empty string (quote values that look like numbers), got {value!r}")
    return value.strip()


def parse_recipe_file(path: Path) -> dict[str, Any]:
    """Parses and validates one recipe file; returns the channels.json recipe entry."""
    where = str(path)
    try:
        data = parse_yaml_subset(path.read_text(encoding="utf-8"), where)
    except ValueError as exc:
        raise RecipeError(str(exc)) from exc

    for key in data:
        if key not in RECIPE_KEYS:
            raise RecipeError(f"{where}: unknown field '{key}' (allowed: {list(RECIPE_KEYS)})")

    recipe_id = _require_str(data["id"], f"{where}: id") if data.get("id") is not None else path.stem
    if len(recipe_id) > MAX_RECIPE_ID_LEN:
        raise RecipeError(f"{where}: id '{recipe_id}' is {len(recipe_id)} chars, maximum is {MAX_RECIPE_ID_LEN}")
    if not _RECIPE_ID_RE.match(recipe_id):
        raise RecipeError(f"{where}: id '{recipe_id}' must match [A-Za-z0-9][A-Za-z0-9._+-]*")

    name = _require_str(data["name"], f"{where}: name") if data.get("name") is not None else recipe_id

    models = data.get("models")
    if not isinstance(models, list) or not models:
        raise RecipeError(f"{where}: models must be a non-empty list")
    model_list = [_require_str(m, f"{where}: models[{i}]") for i, m in enumerate(models)]

    uart = data.get("uart")
    if not isinstance(uart, dict) or not uart:
        raise RecipeError(f"{where}: uart must override at least one of {list(UART_KEYS)}")
    for key in uart:
        if key == "poll_ms":
            raise RecipeError(f"{where}: uart.poll_ms is not a recipe field")
        if key not in UART_KEYS:
            raise RecipeError(f"{where}: unknown uart key '{key}' (allowed: {list(UART_KEYS)})")
    uart_out = {key: validate_uart_field(key, uart[key], f"{where}: uart.{key}") for key in UART_KEYS if key in uart}

    verified = data.get("verified", False)
    if not isinstance(verified, bool):
        raise RecipeError(f"{where}: verified must be true or false, got {verified!r}")

    notes = data.get("notes")
    notes_out = "" if notes is None else _require_str(notes, f"{where}: notes")

    return {
        "id": recipe_id,
        "name": name,
        "models": model_list,
        "uart": uart_out,
        "verified": verified,
        "notes": notes_out,
    }


def load_brand_recipes(brand: str, recipes_dir: Path = RECIPES_DIR) -> list[dict[str, Any]]:
    """Loads and validates every recipe of one brand (sorted by id); ids must be unique."""
    brand_dir = recipes_dir / brand
    if not brand_dir.is_dir():
        return []
    recipes: list[dict[str, Any]] = []
    seen: dict[str, Path] = {}
    for path in sorted(brand_dir.glob("*.yaml")):
        recipe = parse_recipe_file(path)
        if recipe["id"] in seen:
            raise RecipeError(f"{path}: duplicate recipe id '{recipe['id']}' (also in {seen[recipe['id']].name})")
        seen[recipe["id"]] = path
        recipes.append(recipe)
    return sorted(recipes, key=lambda r: r["id"])


def validate_recipe_catalog(
    recipes_dir: Path = RECIPES_DIR,
    brands: list[str] | None = None,
) -> dict[str, list[dict[str, Any]]]:
    """Validates the whole catalogue: every folder must be an existing brand. Returns {brand: recipes}."""
    known = list(brands) if brands is not None else get_available_brands()
    if recipes_dir.is_dir():
        for entry in sorted(recipes_dir.iterdir()):
            if entry.is_dir() and entry.name not in known:
                raise RecipeError(f"{entry}: no matching yaml/brands/{entry.name}.yaml (known brands: {known})")
    return {brand: load_brand_recipes(brand, recipes_dir) for brand in known}
