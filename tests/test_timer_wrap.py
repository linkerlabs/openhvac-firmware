"""millis() wraps every 49.7 days: timers are compared through modules/utils/timer_math.h only."""

import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HELPER = "timer_math.h"

CLOCK = r"(?:millis\(\)|micros\(\)|\bnow(?:_ms)?\b)"
CMP = r"(?:<=|>=|(?<![-<>])>(?!>)|(?<!<)<(?!<))"
# What a subtraction can take away: a name or a member chain
TERM = r"[A-Za-z_]\w*(?:(?:->|::|\.)\w+)*(?:\(\))?"

RAW_PATTERNS = [
    re.compile(rf"{CLOCK}\)?\s*{CMP}"),                                    # millis() > x
    re.compile(rf"{CMP}\s*{CLOCK}"),                                       # x < now
    re.compile(rf"(?:{CLOCK}|\b(?:current|uptime_ms)\b)\s*-\s*{TERM}\)?\s*{CMP}"),  # now - x >= y
    re.compile(rf"deadline\w*\s*{CMP}|{CMP}\s*(?:this->)?\w*deadline"),       # x >= deadline
]

# Comparisons of the clock itself against a constant ("time since boot"), each safe across the wrap for the reason given
ALLOWED = {
    ("bus_monitor.cpp", "millis() < timeouts::BOOT_HANDSHAKE_GRACE_MS"): "behind the boot_grace_over_ latch",
    ("restart_diagnostics.cpp", "now_ms >= STABLE_AFTER_MS"): "boot stages only advance",
    ("system_lifecycle.cpp", "(now_ms > 0) ? now_ms : millis()"): "0 means: read the clock here",
}


def raw_comparison(line: str) -> bool:
    code = line.split("//")[0]
    return any(p.search(code) for p in RAW_PATTERNS)


def sources() -> list[Path]:
    files = [p for p in (ROOT / "components").rglob("*") if p.suffix in (".h", ".cpp", ".c")]
    files += (ROOT / "yaml").rglob("*.yaml")
    return [p for p in files if p.name != HELPER]


class TestTimerWrap(unittest.TestCase):
    def test_no_raw_timer_comparisons(self):
        found = []
        used = set()
        for path in sources():
            for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
                if not raw_comparison(line):
                    continue
                allowed = [key for key in ALLOWED if key[0] == path.name and key[1] in line]
                if allowed:
                    used.update(allowed)
                else:
                    found.append(f"{path.relative_to(ROOT)}:{number}: {line.strip()}")
        self.assertEqual(found, [], "compare times with the helpers of modules/utils/timer_math.h")
        self.assertEqual(set(ALLOWED) - used, set(), "stale allow-list entry")

    def test_the_pattern_catches_raw_forms(self):
        for line in (
            "if (millis() > this->watchdog_deadline_ms_) {",
            "if (millis() - this->last_refusal_log_ms_ >= 10000) {",
            "if (now - slot.started_ms >= TIMEOUT_MS) {",
            "const uint32_t e = (now >= this->last_emit_ms_) ? 1 : 0;",
            "return (millis() - this->stats_.last_activity_ms > timeout_ms);",
            "if (this->deadline_ms_ <= t) {",
        ):
            with self.subTest(line=line):
                self.assertTrue(raw_comparison(line))

    def test_the_pattern_leaves_helper_calls_alone(self):
        for line in (
            "if (has_elapsed(now, this->last_ms_, 10)) {",
            "if (elapsed_ms(now, slot.started_ms) > elapsed_ms(now, target->started_ms)) target = &slot;",
            "if (deadline_reached(millis(), this->watchdog_deadline_ms_ + 1)) {",
            "if (uptime_ms >= ota_constants::PROBATION_MS) {",
            "uint32_t phase = now_ms % 1000;",
            "while (elapsed_ms < cal_constants::WINDOW_DURATION_MS) {",
        ):
            with self.subTest(line=line):
                self.assertFalse(raw_comparison(line))


if __name__ == "__main__":
    unittest.main()
