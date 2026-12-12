"""Every component file that reads a build macro includes defines.h itself.

ESPHome writes USE_* and our OPENHVAC_* identity macros into esphome/core/defines.h. A Docker build force-includes it through
the precompiled header; a native Windows build has none, so a file that relies on it silently compiles the other branch.
"""

import re
import unittest
from pathlib import Path

COMPONENTS = Path(__file__).resolve().parents[1] / "components"
CONDITION = re.compile(r"^\s*#\s*(?:if|ifdef|ifndef|elif)\b(.*)$", re.M)
# USE_ESP32*, USE_ESP_IDF and USE_ARDUINO are compiler flags, not defines.h entries.
FROM_DEFINES = re.compile(r"\bUSE_(?!ESP32|ESP_IDF|ARDUINO)\w+|\bOPENHVAC_FAULT_\w+")
IDENTITY = re.compile(r"\bOPENHVAC_(?:BRAND|FIRMWARE_VERSION|HVAC_INTEGRATION|HVAC_LIB_VERSION)\b")
GENERATED = ("build_info.h", "linter_defaults.h")


class TestBuildMacroIncludes(unittest.TestCase):
    def test_files_that_read_build_macros_include_defines(self):
        missing = []
        for path in sorted(COMPONENTS.rglob("*")):
            if path.suffix not in (".h", ".cpp") or path.name in GENERATED:
                continue
            source = path.read_text(encoding="utf-8")
            reads = IDENTITY.search(source) or any(FROM_DEFINES.search(c) for c in CONDITION.findall(source))
            if reads and '#include "esphome/core/defines.h"' not in source:
                missing.append(path.relative_to(COMPONENTS).as_posix())
        self.assertEqual(missing, [])


if __name__ == "__main__":
    unittest.main()
