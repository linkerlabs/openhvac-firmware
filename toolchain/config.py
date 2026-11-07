"""Configuration parser and metadata resolver."""

import re
import subprocess
from datetime import datetime, timezone
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
YAML_ROOT = REPO_ROOT / "yaml"
BOARD_DIR = YAML_ROOT / "board"
SERVICES_DIR = YAML_ROOT / "services"
BRANDS_DIR = YAML_ROOT / "brands"
EXPERIMENTAL_DIR = YAML_ROOT / "experimental"
DIST_DIR = REPO_ROOT / "dist"
BUILD_DIR = REPO_ROOT / ".build"
VERSION_FILE = YAML_ROOT / "version.yaml"

DEFAULT_DOCKER_IMAGE = "ghcr.io/esphome/esphome"
DEFAULT_ESPHOME_TAG = "stable"
CACHE_VOLUME_NAME = "openhvac_cache"


def parse_simple_yaml(filepath: Path) -> dict[str, str]:
    """Lightweight zero-dependency key-value parser for top-level YAML fields."""
    result = {}
    if not filepath.exists():
        return result
    with open(filepath, "r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            if ":" in line:
                key, val = line.split(":", 1)
                key = key.strip()
                val = val.strip().strip('"').strip("'")
                result[key] = val
    return result


def get_git_tag() -> str | None:
    """Returns exact git tag if currently checked out on one, else None."""
    try:
        res = subprocess.run(
            ["git", "describe", "--tags", "--exact-match"],
            cwd=REPO_ROOT,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            timeout=2,
        )
        if res.returncode == 0 and res.stdout.strip():
            return res.stdout.strip()
    except Exception:
        pass
    return None


def get_git_commit_hash() -> str:
    """Returns short commit hash or 'unknown'."""
    try:
        res = subprocess.run(
            ["git", "rev-parse", "--short", "HEAD"],
            cwd=REPO_ROOT,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            timeout=2,
        )
        if res.returncode == 0 and res.stdout.strip():
            return res.stdout.strip()
    except Exception:
        pass
    return "unknown"


def resolve_firmware_version() -> str:
    """Resolves release version: Git tag > yaml/version.yaml > fallback."""
    tag = get_git_tag()
    if tag:
        return tag

    vfile = VERSION_FILE if VERSION_FILE.exists() else (REPO_ROOT / "version.yaml")
    vdata = parse_simple_yaml(vfile)
    if "version" in vdata:
        return vdata["version"]

    return "1.0.0"


def resolve_default_board() -> str:
    """Resolves default board from yaml/version.yaml or first board found."""
    vfile = VERSION_FILE if VERSION_FILE.exists() else (REPO_ROOT / "version.yaml")
    vdata = parse_simple_yaml(vfile)
    if "default_board" in vdata:
        return vdata["default_board"]
    available = get_available_boards()
    return available[0] if available else "rev1_0"


def get_build_timestamp() -> str:
    """Returns compact UTC timestamp: YYYYMMDD-HHMM."""
    return datetime.now(timezone.utc).strftime("%Y%m%d-%H%M")


def get_available_boards() -> list[str]:
    """Returns all board profiles under yaml/board/*.yaml."""
    if not BOARD_DIR.exists():
        return []
    return sorted(p.stem for p in BOARD_DIR.glob("*.yaml"))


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
    raise FileNotFoundError(f"Brand integration '{brand}' not found in yaml/brands/ or yaml/experimental/")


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


def format_duration(seconds: float) -> str:
    """Formats elapsed seconds into a readable string (e.g. '1m 24.2s' or '14.2s')."""
    if seconds < 60:
        return f"{seconds:.1f}s"
    minutes = int(seconds // 60)
    rem_seconds = seconds % 60
    return f"{minutes}m {rem_seconds:.1f}s"


def get_board_metadata(board: str) -> dict[str, str]:
    """Reads openhvac_nvs and board pin substitutions from yaml/board/<board>.yaml."""
    bfile = BOARD_DIR / f"{board}.yaml"
    result = {
        "board_name": board,
        "board_version": "1.0.0",
        "cal_vref": "1100",
        "cal_divider": "2.0",
        "mfg_batch": "unknown",
        "hvac_tx_pin": "GPIO17",
        "hvac_rx_pin": "GPIO16",
        "status_led_pin": "GPIO2",
        "buck_adc_pin": "GPIO33",
        "diag_tx_pin": "GPIO1",
        "diag_rx_pin": "GPIO3",
    }
    if not bfile.exists():
        return result
    try:
        with open(bfile, "r", encoding="utf-8") as f:
            in_section = None
            for line in f:
                stripped = line.strip()
                if stripped.startswith("openhvac_nvs:"):
                    in_section = "nvs"
                    continue
                elif stripped.startswith("substitutions:"):
                    in_section = "subs"
                    continue
                elif stripped and not line.startswith(" ") and not line.startswith("\t"):
                    in_section = None
                    continue

                if in_section and ":" in stripped and not stripped.startswith("#"):
                    k, v = stripped.split(":", 1)
                    k = k.strip()
                    v = v.split("#")[0].strip().strip('"').strip("'")
                    result[k] = v
    except Exception:
        pass
    return result


