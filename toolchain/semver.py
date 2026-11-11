"""Semantic Versioning (SemVer 2.0.0) parser and bump state machine."""

import re


def parse_semver(version_str: str) -> tuple[int, int, int, str]:
    """Parses a semantic version string (e.g. '1.0.0', 'v1.2.3-rc1') into components."""
    clean = version_str.strip().lstrip("v")
    match = re.match(r"^(\d+)\.(\d+)\.(\d+)(?:-([0-9A-Za-z.-]+))?$", clean)
    if not match:
        raise ValueError(f"Invalid Semantic Version format: '{version_str}' (expected X.Y.Z or X.Y.Z-prerelease)")
    major = int(match.group(1))
    minor = int(match.group(2))
    patch = int(match.group(3))
    prerelease = match.group(4) or ""
    return major, minor, patch, prerelease


def bump_version(current_ver: str, bump_type: str) -> str:
    """
    Computes new version given current version and bump type:
      - 'patch'      : 1.0.0 -> 1.0.1 (or 1.0.0-alpha.1 -> 1.0.0)
      - 'minor'      : 1.0.0 -> 1.1.0
      - 'major'      : 1.0.0 -> 2.0.0
      - 'alpha'      : 1.0.0 -> 1.0.0-alpha.1 (or 1.0.0-alpha.1 -> 1.0.0-alpha.2)
      - 'beta'       : 1.0.0 -> 1.0.0-beta.1 (or 1.0.0-alpha.1 -> 1.0.0-beta.1)
      - 'rc'         : 1.0.0 -> 1.0.0-rc.1
      - 'prerelease' : increments current pre-release, or defaults to alpha
      - or an explicit version string: '1.2.0', '1.0.0-alpha.1'
    """
    bump_lower = bump_type.lower()
    major, minor, patch, pre = parse_semver(current_ver)

    # 1. Finalize pre-release to stable (strip pre-release suffix)
    if bump_lower in ("finalize", "stable"):
        return f"{major}.{minor}.{patch}"

    # 2. Advance milestone target while remaining in pre-release
    if bump_lower in ("prepatch", "preminor", "premajor"):
        target_stage = "alpha"
        if pre:
            m_pre = re.match(r"^([a-zA-Z]+)(?:[.-]?(\d+))?$", pre)
            if m_pre:
                target_stage = m_pre.group(1).lower()

        if bump_lower == "prepatch":
            return f"{major}.{minor}.{patch + 1}-{target_stage}.1"
        elif bump_lower == "preminor":
            return f"{major}.{minor + 1}.0-{target_stage}.1"
        elif bump_lower == "premajor":
            return f"{major + 1}.0.0-{target_stage}.1"

    if bump_lower in ("patch", "minor", "major"):
        if pre:
            # Finalize pre-release to stable
            if bump_lower == "patch":
                return f"{major}.{minor}.{patch}"
            elif bump_lower == "minor":
                return f"{major}.{minor + 1}.0"
            elif bump_lower == "major":
                return f"{major + 1}.0.0"
        else:
            if bump_lower == "patch":
                patch += 1
            elif bump_lower == "minor":
                minor += 1
                patch = 0
            elif bump_lower == "major":
                major += 1
                minor = 0
                patch = 0
            return f"{major}.{minor}.{patch}"

    if bump_lower in ("alpha", "beta", "rc", "prerelease"):
        target_stage = "alpha" if bump_lower == "prerelease" else bump_lower
        if pre:
            m_pre = re.match(r"^([a-zA-Z]+)(?:[.-]?(\d+))?$", pre)
            curr_stage = m_pre.group(1).lower() if m_pre else "alpha"
            curr_num = int(m_pre.group(2)) if (m_pre and m_pre.group(2)) else 1
            if bump_lower == "prerelease":
                target_stage = curr_stage
            if curr_stage == target_stage:
                next_num = curr_num + 1
            else:
                next_num = 1
            return f"{major}.{minor}.{patch}-{target_stage}.{next_num}"
        else:
            # First pre-release for this version
            # If current version is unreleased genesis baseline 0.0.0, advance to initial 0.1.0 development milestone
            if major == 0 and minor == 0 and patch == 0:
                return f"0.1.0-{target_stage}.1"
            return f"{major}.{minor}.{patch}-{target_stage}.1"

    # Explicit version string passed
    exp_major, exp_minor, exp_patch, exp_pre = parse_semver(bump_type)
    return f"{exp_major}.{exp_minor}.{exp_patch}" + (f"-{exp_pre}" if exp_pre else "")
