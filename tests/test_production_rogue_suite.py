"""Unit tests for the automated rogue firmware test matrix and bench runner."""

import json
import shutil
import tempfile
import unittest
from pathlib import Path

from toolchain.composer import compose_target
from toolchain.config import (
    BUILD_DIR,
    CONFIGS_DIR,
    REPO_ROOT,
    ROGUE_FAULT_PROFILES,
    resolve_firmware_version,
)
from production.ops.artifacts import generate_test_suite_manifest
from production.ops.test_rollback_bench import evaluate_test_conditions


class TestProductionRogueSuite(unittest.TestCase):
    def test_rogue_fault_profiles_definition(self):
        """Verifies that all 6 canonical rogue fault profiles are defined with valid metadata."""
        expected_profiles = [
            "boot_panic",
            "twdt_freeze",
            "dram_starvation",
            "scheduler_peg",
            "wifi_blackout",
            "safe_recovery_loop",
        ]
        for p in expected_profiles:
            self.assertIn(p, ROGUE_FAULT_PROFILES)
            meta = ROGUE_FAULT_PROFILES[p]
            self.assertIn("code", meta)
            self.assertIn("macro", meta)
            self.assertIn("expected_verdict", meta)
            self.assertIn("expected_reset_code", meta)
            self.assertIn("max_duration_s", meta)
            self.assertGreater(meta["max_duration_s"], 0)

    def test_composer_with_fault_injection(self):
        """Verifies that compose_target injects fault_injection substitution and unique app_name."""
        brand = "mitsubishi"
        board = "rev1_0"
        version = resolve_firmware_version(brand)
        timestamp = "20261124-1000"

        composed_file = compose_target(brand, board, version, timestamp, fault_type="boot_panic")
        self.assertTrue(composed_file.exists())
        self.assertIn("-fault-boot-panic", composed_file.name)

        content = composed_file.read_text(encoding="utf-8")
        self.assertIn('fault_injection: "boot_panic"', content)
        self.assertIn('app_name: "openhvac-mitsubishi-fault-boot-panic"', content)
        self.assertIn(f'firmware_version: "{version}"', content)

    def test_test_suite_manifest_generation(self):
        """Verifies that test_suite_manifest.json is generated cleanly with all expected keys."""
        brand = "mock_test_brand"
        board = "rev1_0"
        version = "0.1.0-alpha.6"

        mock_artifacts = [
            {
                "fault_type": "baseline",
                "filename": "openhvac-mitsubishi-rev1_0-baseline.ota.bin",
                "path": "dist/mitsubishi/test_suite/openhvac-mitsubishi-rev1_0-baseline.ota.bin",
                "size_bytes": 1024000,
                "sha256": "abcdef1234567890",
                "expected_verdict": "VALID",
                "expected_reset_code": 0,
                "max_duration_s": 35,
                "description": "Baseline firmware",
            },
            {
                "fault_type": "boot_panic",
                "filename": "openhvac-mitsubishi-rev1_0-fault_boot_panic.ota.bin",
                "path": "dist/mitsubishi/test_suite/openhvac-mitsubishi-rev1_0-fault_boot_panic.ota.bin",
                "size_bytes": 1024500,
                "sha256": "1234567890abcdef",
                "expected_verdict": "ABORTED",
                "expected_reset_code": 4,
                "max_duration_s": 3,
                "description": "Early abort",
            },
        ]

        manifest_path = generate_test_suite_manifest(brand, board, version, mock_artifacts)
        self.assertTrue(manifest_path.exists())

        with open(manifest_path, "r", encoding="utf-8") as f:
            data = json.load(f)

        self.assertEqual(data["schema_version"], 1)
        self.assertEqual(data["brand"], brand)
        self.assertEqual(data["board"], board)
        self.assertEqual(data["baseline_version"], version)
        self.assertEqual(data["test_count"], 2)
        self.assertIn("baseline", data["tests"])
        self.assertIn("boot_panic", data["tests"])

    def test_condition_checker_evaluator(self):
        """Verifies forensic 5-condition evaluator logic for panic rollback."""
        meta = ROGUE_FAULT_PROFILES["boot_panic"]
        mock_diag_output = (
            "======================================================================\n"
            " [SYSTEM] ROLLBACK DETECTED!\n"
            " Active Running Slot: ota_0\n"
            " Condemned Slot:      ota_1\n"
            " Rollback Cause:      panic_crash (ESP_RST_PANIC)\n"
            " Rollback Count:      1\n"
            "======================================================================\n"
        )

        verdict = evaluate_test_conditions("boot_panic", meta, mock_diag_output, reboot_duration_s=2.5)
        self.assertTrue(verdict.passed)
        self.assertTrue(verdict.cond_slot_reverted)
        self.assertTrue(verdict.cond_slot_condemned)
        self.assertTrue(verdict.cond_reset_code_match)
        self.assertTrue(verdict.cond_timing_bounded)
        self.assertEqual(verdict.captured_slot, "ota_0")
        self.assertEqual(verdict.captured_reset_code, 4)


if __name__ == "__main__":
    unittest.main()
