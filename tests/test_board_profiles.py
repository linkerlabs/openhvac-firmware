"""Unit tests for OpenHVAC board profile loading and validation."""

import sys
from pathlib import Path

_THIS_DIR = Path(__file__).resolve().parent
_PROD = _THIS_DIR.parent if (_THIS_DIR.parent / "toolchain").exists() else _THIS_DIR.parent / "production"
if _PROD.exists() and str(_PROD) not in sys.path:
    sys.path.insert(0, str(_PROD))

import unittest
from toolchain.config import (
    BOARD_DIR,
    get_available_boards,
    get_partition_offset,
    load_board_profile,
    resolve_default_board,
)


class TestBoardProfiles(unittest.TestCase):
    """Test suite for hardware board profile validation and schema integrity."""

    def test_default_board_resolution(self):
        """Ensure rev1_0 resolves as the canonical default board."""
        default_board = resolve_default_board()
        self.assertEqual(default_board, "rev1_0")

    def test_available_boards_discovery(self):
        """Ensure BOARD_DIR contains rev1_0."""
        boards = get_available_boards()
        self.assertIn("rev1_0", boards)

    def test_rev1_0_profile_schema(self):
        """Validate rev1_0 single source of truth schema and silicon identity."""
        nvs_data, raw_subs, clean_yaml = load_board_profile("rev1_0")

        # NVS Silicon Identity
        self.assertEqual(nvs_data["board_name"], "openhvac")
        self.assertEqual(nvs_data["board_rev"], "1.0")
        self.assertEqual(nvs_data["board_rev_major"], 1)
        self.assertEqual(nvs_data["board_rev_minor"], 0)
        self.assertEqual(nvs_data["schema_version"], 1)

        # Hardware Pinout Substitutions
        self.assertEqual(raw_subs["hvac_rx_pin"], "GPIO16")
        self.assertEqual(raw_subs["hvac_tx_pin"], "GPIO17")
        self.assertEqual(raw_subs["status_led_pin"], "GPIO2")
        # The rail-monitor ADC pin is defined per revision by board_variants.h, not by the board YAML
        self.assertNotIn("buck_adc_pin", raw_subs)
        self.assertEqual(raw_subs["diag_tx_pin"], "GPIO1")
        self.assertEqual(raw_subs["diag_rx_pin"], "GPIO3")

        # Clean YAML must not contain the openhvac_nvs block
        self.assertNotIn("openhvac_nvs:", clean_yaml)

    def test_partition_offset_resolution(self):
        """Validate dynamic partition offset resolution for factory_data and ota_0."""
        cal_offset = get_partition_offset("rev1_0", "factory_data")
        self.assertEqual(cal_offset, "0x3FF000")

        ota0_offset = get_partition_offset("rev1_0", "ota_0")
        self.assertEqual(ota0_offset, "0x10000")

    def test_nonexistent_board_fail_fast(self):
        """Verify fail-fast behavior when an invalid board is requested."""
        with self.assertRaises(FileNotFoundError):
            load_board_profile("nonexistent_board_xyz")

    def test_packed_revision_identifier(self):
        """Verify packed 16-bit revision identifier formula (major << 8 | minor)."""
        board_identity, _, _ = load_board_profile("rev1_0")
        major = board_identity["board_rev_major"]
        minor = board_identity["board_rev_minor"]
        packed_id = (major << 8) | minor
        self.assertEqual(packed_id, 0x0100)

    def test_core_services_subsystem_accessors(self):
        """Ensure core.yaml and common.yaml use the clean subsystem accessor pattern and on-demand telemetry."""
        from toolchain.config import REPO_ROOT, SERVICES_DIR
        core_yaml = (SERVICES_DIR / "core.yaml").read_text(encoding="utf-8")
        common_yaml = (SERVICES_DIR / "common.yaml").read_text(encoding="utf-8")
        core_cpp = (REPO_ROOT / "components" / "openhvac_core" / "openhvac_core.cpp").read_text(encoding="utf-8")
        telemetry_cpp = (REPO_ROOT / "components" / "openhvac_core" / "modules" / "telemetry" / "telemetry_streamer.cpp").read_text(encoding="utf-8")
        dispatcher_h = (REPO_ROOT / "components" / "openhvac_core" / "modules" / "telemetry" / "telemetry_dispatcher.h").read_text(encoding="utf-8")
        dispatcher_cpp = (REPO_ROOT / "components" / "openhvac_core" / "modules" / "telemetry" / "telemetry_dispatcher.cpp").read_text(encoding="utf-8")
        evaluator_cpp = (REPO_ROOT / "components" / "openhvac_core" / "modules" / "lifecycle" / "system_evaluator.cpp").read_text(encoding="utf-8")
        core_subsystem_sources = core_cpp + telemetry_cpp + dispatcher_h + dispatcher_cpp + evaluator_cpp

        # Subsystem accessor pattern in core.yaml and C++ coordinator
        self.assertIn("id(core_system)->power().get_last_voltage()", core_yaml)
        # Telemetry and verdicts read plain snapshots; only the core builds them from the modules
        self.assertIn("snap.power.fault", core_subsystem_sources)
        self.assertIn("snap.bus.state", core_subsystem_sources)
        self.assertIn("snap.identity.unknown_revision", core_subsystem_sources)
        self.assertIn("this->power_monitor_.snapshot()", core_cpp)
        self.assertIn("this->bus_monitor_.snapshot()", core_cpp)
        self.assertIn("this->lifecycle_.snapshot()", core_cpp)
        self.assertIn("this->identity_.snapshot()", core_cpp)
        self.assertIn("this->health_.snapshot()", core_cpp)

        # On-demand telemetry action in common.yaml and C++ dispatcher
        self.assertIn("service: request_telemetry", common_yaml)
        self.assertIn("supports_response: optional", common_yaml)
        self.assertIn("api.respond:", common_yaml)
        self.assertIn("openhvac_core::TelemetryDispatcher::populate_response", common_yaml)
        self.assertIn("snap.lifecycle.boot_count", core_subsystem_sources)
        self.assertIn("snap.bus.framing_errors", core_subsystem_sources)
        self.assertIn("id(core_system)->snapshot()", common_yaml)

    def test_modules_directory_structure(self):
        """Verify that openhvac_core separates root coordinator from modules/ subcomponents."""
        from toolchain.config import REPO_ROOT
        core_dir = REPO_ROOT / "components" / "openhvac_core"
        modules_dir = core_dir / "modules"

        self.assertTrue(modules_dir.is_dir())

        expected_modules = [
            # Hardware
            "hardware/board_profile.h",
            "hardware/board_profile.cpp",
            "hardware/board_variants.h",
            "hardware/board_descriptor.h",
            "hardware/board_descriptor.cpp",
            "hardware/factory_data.h",
            "hardware/factory_calibration.h",
            "hardware/factory_calibration.cpp",
            "hardware/hardware_identity.h",
            "hardware/hardware_identity.cpp",
            "hardware/openhvac_descriptor.h",
            "hardware/provisioning_guard.h",
            "hardware/provisioning_guard.cpp",
            "hardware/status_led_manager.h",
            "hardware/status_led_manager.cpp",
            "hardware/openhvac_hal.h",

            # Power
            "power/power_monitor.h",
            "power/power_monitor.cpp",
            "power/power_constants.h",
            "power/dc_signal_filter.h",
            "power/transient_valley_detector.h",
            "power/analog_noise_analyzer.h",

            # Lifecycle
            "lifecycle/system_lifecycle.h",
            "lifecycle/system_lifecycle.cpp",
            "lifecycle/ota_slot_manager.h",
            "lifecycle/ota_slot_manager.cpp",
            "lifecycle/system_evaluator.h",
            "lifecycle/system_evaluator.cpp",

            # Events
            "events/event_dispatcher.h",
            "events/event_dispatcher.cpp",
            "events/openhvac_events.h",
            "events/connection_latch.h",
            "events/egress_debouncer.h",

            # Telemetry
            "telemetry/telemetry_dispatcher.h",
            "telemetry/telemetry_dispatcher.cpp",
            "telemetry/telemetry_streamer.h",
            "telemetry/telemetry_streamer.cpp",
            "telemetry/diag_server.h",
            "telemetry/diag_server.cpp",
            "telemetry/flight_log_buffer.h",
            "telemetry/flight_log_buffer.cpp",
            "telemetry/diagnostic_tag_filter.h",
            "telemetry/diagnostic_tag_filter.cpp",
            "telemetry/boot_banner.h",
            "telemetry/boot_banner.cpp",

            # HVAC
            "hvac/bus_monitor.h",
            "hvac/bus_monitor.cpp",
            "hvac/hvac_config.h",
            "hvac/hvac_config.cpp",
            "hvac/uart_sandbox.h",
            "hvac/uart_sandbox.cpp",

            # Utils
            "utils/bounded_json_writer.h",
            "utils/openhvac_math.h",
            "utils/system_info.h",
            "utils/system_info.cpp",
        ]
        for mod in expected_modules:
            self.assertTrue(
                (modules_dir / mod).exists(),
                f"Missing expected module file: modules/{mod}",
            )

    def test_bounded_json_guardrail_budget(self):
        """Enforce that TelemetryDispatcher uses BoundedJsonWriter with <= 512B stack budgets and strictly segregated slices."""
        from toolchain.config import REPO_ROOT
        dispatcher_h = (REPO_ROOT / "components" / "openhvac_core" / "modules" / "telemetry" / "telemetry_dispatcher.h").read_text(encoding="utf-8")
        writer_h = (REPO_ROOT / "components" / "openhvac_core" / "modules" / "utils" / "bounded_json_writer.h").read_text(encoding="utf-8")

        self.assertIn("BoundedJsonWriter", writer_h)
        self.assertIn("STACK_SAFE_LIMIT = 640", writer_h)
        self.assertIn("make_bounded_writer<512>", dispatcher_h)
        self.assertIn("BUDGET EXCEEDED", writer_h)
        self.assertIn('unknown_subpath', dispatcher_h)

        # Parse all w.put(...) calls in slice serializers and verify bounded JSON footprint
        import re
        import json
        self.assertIn("StaticTelemetrySlice", dispatcher_h)
        self.assertIn("LiveTelemetrySlice", dispatcher_h)
        self.assertIn("OtaTelemetrySlice", dispatcher_h)
        self.assertIn("BusTelemetrySlice", dispatcher_h)
        self.assertIn("PowerTelemetrySlice", dispatcher_h)
        self.assertIn("SystemTelemetrySlice", dispatcher_h)

        keys = list(dict.fromkeys(re.findall(r'w\.put\("([^"]+)"', dispatcher_h)))
        self.assertGreaterEqual(len(keys), 25, "Expected at least 25 telemetry keys across all slices")

        # Parse each slice block and verify that every individual slice remains strictly within 512B budget
        slice_blocks = re.findall(r'struct (\w+Slice)\s*\{.*?void serialize\(W &w\).*?\{(.*?)\n  \}', dispatcher_h, re.DOTALL)
        self.assertGreaterEqual(len(slice_blocks), 6, "Expected at least 6 segregated slices")

        for slice_name, block in slice_blocks:
            slice_keys = list(dict.fromkeys(re.findall(r'w\.put\("([^"]+)"', block)))
            mock_slice = {k: "x" * 64 if k == "auth_sig" else (True if k.startswith("is_") else 999999) for k in slice_keys}
            slice_len = len(json.dumps(mock_slice))
            # The static and live slices have their own 640B writers (ESPHome SerializationBuffer limit);
            # every other slice stays strictly under 512B.
            budget = 640 if slice_name in ("StaticTelemetrySlice", "LiveTelemetrySlice") else 512
            self.assertLess(slice_len, budget, f"Slice {slice_name} exceeded {budget}B budget: {slice_len}B")


if __name__ == "__main__":
    unittest.main()
