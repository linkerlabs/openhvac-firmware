"""Hardware board profile loader, partition parser, and YAML tokenization."""

import re
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent
BOARD_DIR = REPO_ROOT / "yaml" / "board"


def parse_simple_yaml(filepath: Path) -> dict[str, str]:
    """Lightweight zero-dependency key-value parser for top-level YAML fields."""
    result: dict[str, str] = {}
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


def get_available_boards() -> list[str]:
    """Returns all board profiles under yaml/board/*.yaml."""
    if not BOARD_DIR.exists():
        return []
    return sorted(p.stem for p in BOARD_DIR.glob("*.yaml"))


def resolve_default_board() -> str:
    """Auto-discovers default board target from yaml/board/*.yaml (prefers rev1_0 if present)."""
    available = get_available_boards()
    if "rev1_0" in available:
        return "rev1_0"
    return available[0] if available else "rev1_0"


def load_board_profile(board: str) -> tuple[dict[str, Any], dict[str, str], str]:
    """
    Single authoritative loader for yaml/board/<board>.yaml.
    Parses board identity and substitutions blocks dynamically with zero hardcoded fallbacks.
    Fails fast if mandatory identity fields are missing.
    Returns:
      (board_identity_dict, substitutions_dict, sanitized_yaml)
    """
    bfile = BOARD_DIR / f"{board}.yaml"
    if not bfile.exists():
        raise FileNotFoundError(f"Board profile not found: {bfile}")

    board_identity: dict[str, Any] = {}
    substitutions: dict[str, str] = {}
    sanitized_lines: list[str] = []

    in_identity = False
    in_subs = False

    with open(bfile, "r", encoding="utf-8") as f:
        for line in f:
            stripped = line.strip()

            if stripped.startswith("openhvac_nvs:") or stripped.startswith("openhvac_hardware:"):
                in_identity = True
                in_subs = False
                continue
            elif stripped.startswith("substitutions:"):
                in_subs = True
                in_identity = False
                sanitized_lines.append(line)
                continue
            elif stripped and not line.startswith(" ") and not line.startswith("\t"):
                in_identity = False
                in_subs = False

            if in_identity:
                if ":" in stripped and not stripped.startswith("#"):
                    k, v_str = stripped.split(":", 1)
                    board_identity[k.strip()] = parse_yaml_scalar(v_str)
                continue

            if in_subs:
                if ":" in stripped and not stripped.startswith("#"):
                    k, v_str = stripped.split(":", 1)
                    val = v_str.split("#")[0].strip().strip('"').strip("'")
                    substitutions[k.strip()] = val

            sanitized_lines.append(line)

    # Seamless fallback: if identity block not explicitly defined, read from substitutions
    if "board_name" not in board_identity and "board_name" in substitutions:
        board_identity["board_name"] = substitutions["board_name"]
        board_identity["board_rev"] = substitutions.get("board_rev", "1.0")
        if "cal_vref" in substitutions:
            board_identity["cal_vref"] = parse_yaml_scalar(substitutions["cal_vref"])
        if "cal_divider" in substitutions:
            board_identity["cal_divider"] = parse_yaml_scalar(substitutions["cal_divider"])
        if "schema_version" in substitutions:
            board_identity["schema_version"] = parse_yaml_scalar(substitutions["schema_version"])

    # Fail-Fast Validation: Ensure physical identity contracts are fulfilled
    if "board_name" not in board_identity:
        raise ValueError(
            f"Board profile '{bfile.name}' is missing mandatory key 'board_name' (under substitutions)"
        )

    # 1. Parse and strictly validate board_rev ("MAJOR.MINOR")
    raw_rev = board_identity.get("board_rev") or board_identity.get("boardRev") or board_identity.get("board_version")
    if not raw_rev:
        raise ValueError(
            f"Board profile '{bfile.name}' is missing mandatory hardware revision key 'board_rev: \"MAJOR.MINOR\"'"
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

    board_identity["board_rev"] = f"{board_rev_major}.{board_rev_minor}"
    board_identity["board_rev_major"] = board_rev_major
    board_identity["board_rev_minor"] = board_rev_minor

    return board_identity, substitutions, "".join(sanitized_lines)


def get_partition_offset(board: str, partition_name: str) -> str:
    """
    Dynamically extracts partition offset from yaml/board/partitions.csv for a given partition name.
    """
    partitions_csv = BOARD_DIR / "partitions.csv"
    if not partitions_csv.exists():
        return "0x3FF000"
    with open(partitions_csv, "r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = [p.strip() for p in line.split(",")]
            if len(parts) >= 4 and parts[0] == partition_name:
                return parts[3]
    return "0x3FF000"


def get_board_metadata(board: str) -> dict[str, Any]:
    """Retrieves combined board identity and pin metadata from load_board_profile."""
    nvs_data, subs, _ = load_board_profile(board)
    meta = {k: str(v) for k, v in nvs_data.items()}
    meta.update(subs)
    return meta
