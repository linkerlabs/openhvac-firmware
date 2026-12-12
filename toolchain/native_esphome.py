"""Picks the host ESPHome CLI for build.py, only when it can run and matches the pinned version."""

from __future__ import annotations

import os
import re
import shutil
import subprocess


def clean_environment(env: dict[str, str] | None = None) -> dict[str, str]:
    """
    The environment for the ESPHome process. The Microsoft Store Python sets PYTHONUSERBASE to its own folder; an
    esphome.exe of another Python installation that inherits it looks for its packages there and fails to import.
    """
    result = dict(os.environ if env is None else env)
    result.pop("PYTHONUSERBASE", None)
    return result


def find_native_esphome(version: str) -> tuple[str | None, dict[str, str], str]:
    """
    (cli, env, "") when the host CLI runs and reports `version`, else (None, env, why). The version is checked
    because openhvac_core patches ESPHome internals.
    """
    cli = shutil.which("esphome")
    if not cli:
        return None, {}, "no host ESPHome CLI"
    why = "host ESPHome does not run"
    # As inherited first: someone may rely on their own PYTHONUSERBASE
    for env in (dict(os.environ), clean_environment()):
        try:
            probe = subprocess.run([cli, "version"], capture_output=True, text=True, env=env, timeout=60)
        except (OSError, subprocess.SubprocessError):
            continue
        found = re.search(r"Version:\s*(\S+)", probe.stdout)
        if probe.returncode != 0 or not found:
            continue
        if found.group(1) == version:
            return cli, env, ""
        why = f"host ESPHome is {found.group(1)}, this firmware is pinned to {version}"
        break
    return None, {}, why
