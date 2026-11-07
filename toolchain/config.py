"""Configuration parser and metadata resolver."""

import re
import subprocess
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent
YAML_ROOT = REPO_ROOT / "yaml"
BOARD_DIR = YAML_ROOT / "board"
SERVICES_DIR = YAML_ROOT / "services"
BRANDS_DIR = YAML_ROOT / "brands"
EXPERIMENTAL_DIR = YAML_ROOT / "experimental"
DIST_DIR = REPO_ROOT / "dist"
BUILD_DIR = REPO_ROOT / ".build"
VERSION_FILE = REPO_ROOT / "VERSION"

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


def is_git_dirty() -> bool:
    """Returns True if the git working tree has uncommitted modifications."""
    try:
        res = subprocess.run(
            ["git", "status", "--porcelain"],
            cwd=REPO_ROOT,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            timeout=2,
        )
        return bool(res.stdout.strip())
    except Exception:
        return False


def get_git_branch() -> str:
    """Returns current git branch name or 'main'."""
    try:
        res = subprocess.run(
            ["git", "rev-parse", "--abbrev-ref", "HEAD"],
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
    return "main"


def sync_build_info_header() -> Path:
    """
    Generates transient components/openhvac_core/build_info.h.
    Only writes to disk if content has changed to preserve Ninja compiler cache mtime.
    """
    commit = get_git_commit_hash()
    dirty_flag = is_git_dirty()
    dirty_suffix = "-dirty" if dirty_flag else ""
    branch = get_git_branch()

    header_path = REPO_ROOT / "components" / "openhvac_core" / "build_info.h"
    content = f"""// Auto-generated build tracking header - DO NOT EDIT MANUALLY
#pragma once

#define OPENHVAC_GIT_COMMIT "{commit}{dirty_suffix}"
#define OPENHVAC_GIT_BRANCH "{branch}"
#define OPENHVAC_IS_DIRTY   {1 if dirty_flag else 0}
"""
    if header_path.exists():
        try:
            existing = header_path.read_text(encoding="utf-8")
            if existing == content:
                return header_path
        except Exception:
            pass

    header_path.parent.mkdir(parents=True, exist_ok=True)
    header_path.write_text(content, encoding="utf-8")
    return header_path


def resolve_firmware_version() -> str:
    """Resolves release version: Git tag > root ./VERSION file > fallback (canonical without 'v' prefix)."""
    tag = get_git_tag()
    if tag:
        return tag.lstrip("v")

    if VERSION_FILE.exists():
        content = VERSION_FILE.read_text(encoding="utf-8").strip()
        if content:
            return content.lstrip("v")

    return "1.0.0"


def resolve_default_board() -> str:
    """Auto-discovers default board target from yaml/board/*.yaml (prefers rev1_0 if present)."""
    available = get_available_boards()
    if "rev1_0" in available:
        return "rev1_0"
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


def parse_yaml_scalar(raw: str) -> Any:
    """Parses scalar types (int, float, bool, str) from a YAML line."""
    raw = raw.strip()
    if "#" in raw and not (raw.startswith('"') and raw.endswith('"')):
        raw = raw.split("#")[0].strip()

    if (raw.startswith('"') and raw.endswith('"')) or (raw.startswith("'") and raw.endswith("'")):
        return raw[1:-1]

    if raw.lower() in ("true", "yes", "on"):
        return True
    if raw.lower() in ("false", "no", "off"):
        return False

    if raw.startswith("0x") or raw.startswith("0X"):
        try:
            return int(raw, 16)
        except ValueError:
            pass

    if re.match(r"^-?\d+$", raw):
        try:
            return int(raw)
        except ValueError:
            pass

    if re.match(r"^-?\d+\.\d+$", raw):
        try:
            return float(raw)
        except ValueError:
            pass

    return raw


def load_board_profile(board: str) -> tuple[dict[str, Any], dict[str, str], str]:
    """
    Single authoritative loader for yaml/board/<board>.yaml.
    Parses openhvac_nvs and substitutions blocks dynamically with zero hardcoded fallbacks.
    Fails fast if mandatory identity fields are missing.
    Returns:
      (openhvac_nvs_dict, substitutions_dict, sanitized_yaml_without_nvs)
    """
    bfile = BOARD_DIR / f"{board}.yaml"
    if not bfile.exists():
        raise FileNotFoundError(f"Board profile not found: {bfile}")

    nvs_data: dict[str, Any] = {}
    substitutions: dict[str, str] = {}
    sanitized_lines: list[str] = []

    in_nvs = False
    in_subs = False

    with open(bfile, "r", encoding="utf-8") as f:
        for line in f:
            stripped = line.strip()

            if stripped.startswith("openhvac_nvs:"):
                in_nvs = True
                in_subs = False
                continue
            elif stripped.startswith("substitutions:"):
                in_subs = True
                in_nvs = False
                sanitized_lines.append(line)
                continue
            elif stripped and not line.startswith(" ") and not line.startswith("\t"):
                in_nvs = False
                in_subs = False

            if in_nvs:
                if ":" in stripped and not stripped.startswith("#"):
                    k, v_str = stripped.split(":", 1)
                    nvs_data[k.strip()] = parse_yaml_scalar(v_str)
                continue

            if in_subs:
                if ":" in stripped and not stripped.startswith("#"):
                    k, v_str = stripped.split(":", 1)
                    val = v_str.split("#")[0].strip().strip('"').strip("'")
                    substitutions[k.strip()] = val

            sanitized_lines.append(line)

    # Fail-Fast Validation: Ensure physical identity contracts are fulfilled
    if "board_name" not in nvs_data:
        raise ValueError(
            f"Board profile '{bfile.name}' is missing mandatory key 'board_name' under openhvac_nvs:"
        )

    # 1. Parse and strictly validate board_rev ("MAJOR.MINOR")
    raw_rev = nvs_data.get("board_rev") or nvs_data.get("boardRev") or nvs_data.get("board_version")
    if not raw_rev:
        raise ValueError(
            f"Board profile '{bfile.name}' is missing mandatory hardware revision key 'board_rev: \"MAJOR.MINOR\"' under openhvac_nvs:"
        )

    rev_match = re.match(r"^(\d+)\.(\d+)$", str(raw_rev).strip())
    if not rev_match:
        raise ValueError(
            f"Invalid board revision format in '{bfile.name}': '{raw_rev}'. "
            f"Hardware revisions must follow strictly 'MAJOR.MINOR' (e.g. '1.0', '1.1'). "
            f"PCBs do not have patch versions."
        )

    board_rev_major = int(rev_match.group(1))
    board_rev_minor = int(rev_match.group(2))

    nvs_data["board_rev"] = f"{board_rev_major}.{board_rev_minor}"
    nvs_data["board_rev_major"] = board_rev_major
    nvs_data["board_rev_minor"] = board_rev_minor

    return nvs_data, substitutions, "".join(sanitized_lines)


def get_partition_offset(board: str, partition_name: str) -> str:
    """
    Dynamically extracts partition offset from yaml/board/partitions.csv for a given partition name.
    """
    partitions_csv = BOARD_DIR / "partitions.csv"
    if not partitions_csv.exists():
        return "0xf000"
    with open(partitions_csv, "r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = [p.strip() for p in line.split(",")]
            if len(parts) >= 4 and parts[0] == partition_name:
                return parts[3]
    return "0xf000"


def get_board_metadata(board: str) -> dict[str, Any]:
    """Retrieves combined board identity and pin metadata from load_board_profile."""
    nvs_data, subs, _ = load_board_profile(board)
    meta = {k: str(v) for k, v in nvs_data.items()}
    meta.update(subs)
    return meta


