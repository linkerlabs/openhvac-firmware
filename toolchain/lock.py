#!/usr/bin/env python3
"""
OpenHVAC Build Lock and Activity Tracking Module
------------------------------------------------
Provides cross-platform build process locking to prevent concurrent compilation
conflicts and tracks the last executed action into a persistent tracking card.
"""

import json
import os
import sys
from datetime import datetime

from .colors import (
    log_error,
    log_info,
    log_warn,
)
from .config import (
    DIST_DIR,
    DIST_REDIRECTED,
    LOCK_FILE,
    TRACKING_FILE,
)


def is_process_running(pid: int) -> bool:
    """Checks whether a process with the given PID is currently active."""
    if pid <= 0:
        return False
    if sys.platform == "win32":
        try:
            import ctypes
            kernel32 = ctypes.windll.kernel32
            PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
            SYNCHRONIZE = 0x00100000
            handle = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, False, pid)
            if not handle:
                return False
            exit_code = ctypes.c_ulong()
            STILL_ACTIVE = 259
            if kernel32.GetExitCodeProcess(handle, ctypes.byref(exit_code)):
                alive = (exit_code.value == STILL_ACTIVE)
            else:
                alive = False
            kernel32.CloseHandle(handle)
            return alive
        except Exception:
            return False
    else:
        try:
            os.kill(pid, 0)
            return True
        except OSError:
            return False


class BuildLock:
    """Exclusive file lock preventing concurrent builds across processes."""

    def __init__(self, action: str, brand: str = "all", board: str = "esp32_4mb"):
        self.action = action
        self.brand = brand
        self.board = board
        self.acquired = False

    def acquire(self) -> bool:
        LOCK_FILE.parent.mkdir(parents=True, exist_ok=True)
        if DIST_REDIRECTED:
            log_info(f"Linked worktree detected: artifacts go to {DIST_DIR}")

        if LOCK_FILE.exists():
            try:
                data = json.loads(LOCK_FILE.read_text(encoding="utf-8"))
                lock_pid = data.get("pid", 0)
                started = data.get("started_at", "unknown")
                active_brand = data.get("brand", "unknown")
                active_action = data.get("action", "build")

                if is_process_running(lock_pid):
                    log_error(
                        f"Another build is currently active (PID {lock_pid})!\n"
                        f"  Target: {active_brand} | Action: {active_action} | Started: {started}\n"
                        f"  Lock File: {LOCK_FILE}\n"
                        f"Aborting early to prevent build artifact collision."
                    )
                    return False
                else:
                    log_warn(f"Removing stale build lock from dead PID {lock_pid} (started {started}).")
                    LOCK_FILE.unlink(missing_ok=True)
            except Exception as e:
                log_warn(f"Could not parse existing lock file ({e}). Resetting lock.")
                LOCK_FILE.unlink(missing_ok=True)

        payload = {
            "pid": os.getpid(),
            "started_at": datetime.now().strftime("%Y-%m-%d %H:%M:%S"),
            "action": self.action,
            "brand": self.brand,
            "board": self.board,
        }
        try:
            LOCK_FILE.write_text(json.dumps(payload, indent=2), encoding="utf-8")
            self.acquired = True
            return True
        except Exception as e:
            log_error(f"Failed to create build lock: {e}")
            return False

    def release(self):
        if not self.acquired:
            return
        if LOCK_FILE.exists():
            try:
                data = json.loads(LOCK_FILE.read_text(encoding="utf-8"))
                if data.get("pid") == os.getpid():
                    LOCK_FILE.unlink(missing_ok=True)
            except Exception:
                LOCK_FILE.unlink(missing_ok=True)
        self.acquired = False

    def __enter__(self):
        if not self.acquire():
            sys.exit(1)
        return self

    def __exit__(self, exc_type, exc_val, exc_tb):
        self.release()


def record_last_action(
    action: str,
    brand: str,
    board: str,
    status: str,
    duration_sec: float = 0.0,
    details: str = "",
):
    """Saves the last executed action into the persistent tracking card file."""
    TRACKING_FILE.parent.mkdir(parents=True, exist_ok=True)
    payload = {
        "action": action,
        "brand": brand,
        "board": board,
        "status": status,
        "timestamp": datetime.now().strftime("%Y-%m-%d %H:%M:%S"),
        "duration_sec": round(duration_sec, 2),
        "details": details,
    }
    try:
        TRACKING_FILE.write_text(json.dumps(payload, indent=2), encoding="utf-8")
    except Exception as e:
        log_warn(f"Failed to save tracking card: {e}")


def load_last_action() -> dict:
    """Loads the last recorded action for display on tracking cards."""
    if not TRACKING_FILE.exists():
        return {}
    try:
        return json.loads(TRACKING_FILE.read_text(encoding="utf-8"))
    except Exception:
        return {}
