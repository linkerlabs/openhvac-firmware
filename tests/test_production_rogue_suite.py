"""Unit tests for the automated rogue firmware test matrix and bench runner."""

import json
import shutil
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from toolchain.composer import compose_target
from toolchain.config import (
    BUILD_DIR,
    CONFIGS_DIR,
    REPO_ROOT,
    ROGUE_FAULT_PROFILES,
    resolve_firmware_version,
)
from production.ops import artifacts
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

    def test_profiles_carry_the_derived_outcome(self):
        """Every profile names its end token, reason and a bounded duration (bench cases R1 to R6)."""
        for name, meta in ROGUE_FAULT_PROFILES.items():
            self.assertTrue(meta["end_token"].startswith("[OPENHVAC:"), name)
            self.assertTrue(meta["expected_outcome"], name)
            self.assertIn("expected_reason", meta)
        # Rollbacks name a reason; Safe Recovery ends on RECOVERY and has none.
        self.assertEqual(ROGUE_FAULT_PROFILES["dram_starvation"]["expected_reason"], "dram_starvation")
        self.assertEqual(ROGUE_FAULT_PROFILES["scheduler_peg"]["expected_reason"], "scheduler_starvation")
        self.assertEqual(ROGUE_FAULT_PROFILES["wifi_blackout"]["expected_reason"], "wifi_cannot_associate")
        self.assertEqual(ROGUE_FAULT_PROFILES["boot_panic"]["expected_reason"], "reset_during_trial")
        self.assertEqual(ROGUE_FAULT_PROFILES["safe_recovery_loop"]["end_token"], "[OPENHVAC:RECOVERY] state=entered")
        self.assertIsNone(ROGUE_FAULT_PROFILES["safe_recovery_loop"]["expected_reason"])
        # The 300 s Wi-Fi ceiling must fit inside the profile's window
        self.assertGreater(ROGUE_FAULT_PROFILES["wifi_blackout"]["max_duration_s"], 305)

    def test_stage_rogue_artifact_uses_version_naming_and_manifest(self):
        """Staged image: openhvac-<brand>-<version>-fault_<profile>.ota.bin (no board), manifest.json with identity."""
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            build_dir = tmp_path / "configs" / ".esphome" / "build" / "openhvac-mitsubishi-fault-boot-panic" / "build"
            build_dir.mkdir(parents=True)
            (build_dir / "firmware.ota.bin").write_bytes(b"\x00" * 4096)
            dist = tmp_path / "dist"

            with mock.patch.object(artifacts, "DIST_DIR", dist), mock.patch.object(
                artifacts, "CONFIGS_DIR", tmp_path / "configs"
            ):
                art = artifacts.stage_rogue_artifact("mitsubishi", "0.1.0-alpha.6", "boot_panic")
                art2 = dict(art, profile="twdt_freeze", file="openhvac-mitsubishi-0.1.0-alpha.6-fault_twdt_freeze.ota.bin")
                (dist / "mitsubishi" / "test_suite" / art2["file"]).write_bytes(b"x")
                # staging of the earlier layout must disappear
                suite = dist / "mitsubishi" / "test_suite"
                (suite / "openhvac-mitsubishi-rev1_0-fault_boot_panic.ota.bin").write_bytes(b"old")
                (suite / "openhvac-mitsubishi-rev1_0-baseline.ota.bin").write_bytes(b"old")
                (suite / "test_suite_manifest.json").write_text("{}", encoding="utf-8")

                manifest_path = artifacts.generate_test_suite_manifest("mitsubishi", "0.1.0-alpha.6", [art, art2])

                self.assertEqual(manifest_path.name, "manifest.json")
                self.assertEqual(art["file"], "openhvac-mitsubishi-0.1.0-alpha.6-fault_boot_panic.ota.bin")
                self.assertNotIn("rev1_0", art["file"])
                self.assertTrue((suite / art["file"]).is_file())
                self.assertFalse((suite / "openhvac-mitsubishi-rev1_0-fault_boot_panic.ota.bin").exists())
                self.assertFalse((suite / "openhvac-mitsubishi-rev1_0-baseline.ota.bin").exists())
                self.assertFalse((suite / "test_suite_manifest.json").exists())

                data = json.loads(manifest_path.read_text(encoding="utf-8"))
                self.assertEqual(data["schema_version"], 2)
                self.assertEqual(data["brand"], "mitsubishi")
                self.assertEqual(data["image_count"], 2)
                by_profile = {img["profile"]: img for img in data["images"]}
                self.assertEqual(set(by_profile), {"boot_panic", "twdt_freeze"})
                img = by_profile["boot_panic"]
                for key in (
                    "profile", "file", "sha256", "firmware_version", "git_commit", "short_sha",
                    "expected_outcome", "expected_end_token", "expected_reason", "max_duration_s",
                ):
                    self.assertIn(key, img)
                self.assertEqual(len(img["sha256"]), 64)
                self.assertEqual(img["expected_end_token"], "[OPENHVAC:ROLLBACK]")
                self.assertEqual(img["max_duration_s"], ROGUE_FAULT_PROFILES["boot_panic"]["max_duration_s"])

                # Non-destructive merge: a later single-profile build keeps the other image
                art["max_duration_s"] = 99
                generate = artifacts.generate_test_suite_manifest("mitsubishi", "0.1.0-alpha.6", [art])
                data = json.loads(generate.read_text(encoding="utf-8"))
                self.assertEqual({i["profile"] for i in data["images"]}, {"boot_panic", "twdt_freeze"})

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
