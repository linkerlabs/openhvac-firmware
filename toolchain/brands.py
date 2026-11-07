"""Brand discovery and HVAC integration driver resolution."""

import re
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
BRANDS_DIR = REPO_ROOT / "yaml" / "brands"
EXPERIMENTAL_DIR = REPO_ROOT / "yaml" / "experimental"


def get_available_brands() -> list[str]:
    """Returns all production brand HVAC implementations under yaml/brands/*.yaml."""
    if not BRANDS_DIR.exists():
        return []
    return sorted(p.stem for p in BRANDS_DIR.glob("*.yaml"))


def get_available_experimental_brands() -> list[str]:
    """Returns all experimental/lab brand implementations under yaml/experimental/*.yaml."""
    if not EXPERIMENTAL_DIR.exists():
        return []
    return sorted(p.stem for p in EXPERIMENTAL_DIR.glob("*.yaml"))


def resolve_brand_file(brand: str) -> tuple[Path, str]:
    """
    Resolves the brand YAML file and its category ('brands' or 'experimental').
    Returns (path, category_folder_name).
    """
    prod_path = BRANDS_DIR / f"{brand}.yaml"
    if prod_path.exists():
        return prod_path, "brands"
    exp_path = EXPERIMENTAL_DIR / f"{brand}.yaml"
    if exp_path.exists():
        return exp_path, "experimental"
    raise FileNotFoundError(
        f"Brand integration '{brand}' not found in yaml/brands/ or yaml/experimental/"
    )


def get_brand_driver_info(brand: str) -> dict[str, str]:
    """
    Extracts driver information (origin repository and pinned ref/version)
    from a brand YAML configuration without requiring external dependencies.
    """
    path, _ = resolve_brand_file(brand)
    info = {"source": "Native ESPHome Core", "ref": "Built-in"}
    try:
        with open(path, "r", encoding="utf-8") as f:
            content = f.read()
        url_m = re.search(r"url:\s*([^\s\n]+)", content)
        ref_m = re.search(r"ref:\s*['\"]?([^'\"\n]+)['\"]?", content)
        if url_m:
            info["source"] = url_m.group(1).replace("https://github.com/", "")
        if ref_m:
            info["ref"] = ref_m.group(1)
    except Exception:
        pass
    return info
