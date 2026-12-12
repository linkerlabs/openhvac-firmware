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
        # Pinned as "ref: <commit>  # <tag>": show the tag
        ref_m = (re.search(r"ref:\s*[0-9a-f]{40}\s*#\s*(\S+)", content)
                 or re.search(r"ref:\s*['\"]?([^'\"\n]+)['\"]?", content))
        if url_m:
            info["source"] = url_m.group(1).replace("https://github.com/", "")
        if ref_m:
            info["ref"] = ref_m.group(1)
    except Exception:
        pass
    return info


def get_brand_display_metadata(brand: str) -> dict[str, str]:
    """
    Extracts brand display name, protocol port, and display label
    from yaml/brands/<brand>.yaml substitutions block.
    Guarantees self-describing brand metadata for Home Assistant consumption.
    """
    try:
        path, _ = resolve_brand_file(brand)
        content = path.read_text(encoding="utf-8")

        name_m = re.search(r"hvac_brand_name:\s*['\"]?([^'\"\n]+)['\"]?", content)
        port_m = re.search(r"hvac_protocol_port:\s*['\"]?([^'\"\n]+)['\"]?", content)

        brand_name = name_m.group(1).strip() if name_m else brand.replace("_", " ").title()
        protocol_port = port_m.group(1).strip() if port_m else "UART"

        if protocol_port and protocol_port != "UART" and protocol_port not in brand_name:
            display_name = f"{brand_name} ({protocol_port})"
        else:
            display_name = brand_name

        return {
            "brand": brand,
            "brand_name": brand_name,
            "protocol_port": protocol_port,
            "display_name": display_name,
        }
    except Exception:
        clean_name = brand.replace("_", " ").title()
        return {
            "brand": brand,
            "brand_name": clean_name,
            "protocol_port": "UART",
            "display_name": clean_name,
        }


def get_brand_version(brand: str) -> str | None:
    """
    Reads declared brand_version from the brand YAML configuration.
    Returns clean SemVer string without 'v' prefix, or None if not set.
    """
    try:
        path, _ = resolve_brand_file(brand)
        content = path.read_text(encoding="utf-8")
        match = re.search(r"brand_version:\s*['\"]?([^'\"\n]+)['\"]?", content)
        if match:
            return match.group(1).strip().lstrip("v")
    except Exception:
        pass
    return None


def set_brand_version(brand: str, new_version: str) -> bool:
    """
    Atomically updates the brand_version in yaml/brands/<brand>.yaml.
    Preserves all comments and existing whitespace structure.
    """
    try:
        path, _ = resolve_brand_file(brand)
        content = path.read_text(encoding="utf-8")
        clean_ver = new_version.strip().lstrip("v")
        if re.search(r"brand_version:\s*['\"]?[^'\"\n]+['\"]?", content):
            new_content = re.sub(
                r"brand_version:\s*['\"]?[^'\"\n]+['\"]?",
                f'brand_version: "{clean_ver}"',
                content,
            )
        else:
            # Insert brand_version inside substitutions block
            sub_match = re.search(r"(substitutions:\s*\n)", content)
            if sub_match:
                insert_pos = sub_match.end()
                new_content = (
                    content[:insert_pos]
                    + f'  brand_version: "{clean_ver}"\n'
                    + content[insert_pos:]
                )
            else:
                new_content = content + f'\nsubstitutions:\n  brand_version: "{clean_ver}"\n'
        path.write_text(new_content, encoding="utf-8")
        return True
    except Exception:
        return False

