"""Host-Native C++ SIL Unit Test Runner.

Executes Host Software-in-the-Loop (SIL) C++ unit tests in under 1 second.
Automatically selects local g++/clang++ if available, or falls back to
containerized execution inside the standardized ESPHome Docker image.
"""

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

from .colors import (
    log_error,
    log_info,
    log_success,
    log_warn,
)
from .config import (
    DEFAULT_DOCKER_IMAGE,
    DEFAULT_ESPHOME_TAG,
    REPO_ROOT,
)


def get_test_sources() -> list[str]:
    """Return relative paths of all C++ test files and production module sources."""
    sources = [
        "tests/cpp/test_main.cpp",
        "tests/cpp/test_bounded_json_writer.cpp",
        "tests/cpp/test_flight_log_buffer.cpp",
        "tests/cpp/test_factory_structs.cpp",
        "tests/cpp/test_board_descriptor.cpp",
        "tests/cpp/test_board_table.cpp",
        "tests/cpp/test_bus_gate.cpp",
        "tests/cpp/test_diagnostic_tag_filter.cpp",
        "tests/cpp/test_system_lifecycle.cpp",
        "tests/cpp/test_factory_calibration.cpp",
        "tests/cpp/test_telemetry_dispatcher.cpp",
        "tests/cpp/test_ota_rollback.cpp",
        "tests/cpp/test_ota_multi_boot.cpp",
        "tests/cpp/test_system_evaluator.cpp",
        "tests/cpp/test_bus_monitor.cpp",
        "tests/cpp/test_hvac_config.cpp",
        "tests/cpp/test_system_info.cpp",
        "tests/cpp/test_openhvac_math.cpp",
        "tests/cpp/test_metric_recorder.cpp",
        "tests/cpp/test_uart_sandbox.cpp",
        "tests/cpp/test_bus_plan.cpp",
        "tests/cpp/test_event_dispatcher.cpp",
        "tests/cpp/test_power_monitor.cpp",
        "tests/cpp/test_status_led.cpp",
        "tests/cpp/test_diag_orchestrator.cpp",
        "tests/cpp/test_boot_banner.cpp",
        "tests/cpp/test_platform_snapshot.cpp",
        "tests/cpp/test_captive_portal.cpp",
        "tests/cpp/test_ota_lock.cpp",
        "tests/cpp/test_diag_link.cpp",
        "tests/cpp/test_ap_password.cpp",
        "tests/cpp/test_boot_reporter.cpp",
        "tests/cpp/test_partition_inspector.cpp",
        "tests/cpp/test_console_uart.cpp",
        "tests/cpp/test_firmware_history.cpp",
        "tests/cpp/test_ota_hardening.cpp",
        "tests/cpp/test_wp_ota2.cpp",
        "tests/cpp/test_wp_ota2b.cpp",
        "tests/cpp/test_wp_ota2c.cpp",
        "tests/cpp/test_lifecycle_tokens.cpp",
        "tests/cpp/test_wp_id1b.cpp",
        "tests/cpp/test_wp_id1c.cpp",
        "tests/cpp/test_setup_state.cpp",
        "tests/cpp/test_core_commands.cpp",
        "tests/cpp/test_frame_hex.cpp",
        "tests/cpp/test_rtc_state_store.cpp",
        "tests/cpp/test_restart_diagnostics.cpp",
        "tests/cpp/test_fault_schedule.cpp",
        "tests/cpp/test_setup_ap_name.cpp",
        "tests/cpp/test_timer_math.cpp",
        "components/openhvac_core/modules/hardware/board_profile.cpp",
        "components/openhvac_core/modules/hardware/board_descriptor.cpp",
        "components/openhvac_core/modules/hardware/factory_calibration.cpp",
        "components/openhvac_core/modules/hardware/hardware_identity.cpp",
        "components/openhvac_core/modules/hardware/status_led_manager.cpp",
        "components/openhvac_core/modules/hardware/openhvac_descriptor.cpp",
        "components/openhvac_core/modules/power/power_monitor.cpp",
        "components/openhvac_core/modules/lifecycle/system_lifecycle.cpp",
        "components/openhvac_core/modules/lifecycle/system_rtc_store.cpp",
        "components/openhvac_core/modules/lifecycle/restart_diagnostics.cpp",
        "components/openhvac_core/modules/lifecycle/ota_slot_manager.cpp",
        "components/openhvac_core/modules/lifecycle/partition_inspector.cpp",
        "components/openhvac_core/modules/lifecycle/boot_qualifier.cpp",
        "components/openhvac_core/modules/lifecycle/boot_reporter.cpp",
        "components/openhvac_core/modules/lifecycle/firmware_history.cpp",
        "components/openhvac_core/modules/lifecycle/wifi_gate.cpp",
        "components/openhvac_core/modules/lifecycle/system_evaluator.cpp",
        "components/openhvac_core/modules/events/event_dispatcher.cpp",
        "components/openhvac_core/modules/telemetry/flight_log_buffer.cpp",
        "components/openhvac_core/modules/telemetry/diagnostic_tag_filter.cpp",
        "components/openhvac_core/modules/telemetry/telemetry_dispatcher.cpp",
        "components/openhvac_core/modules/telemetry/diag_orchestrator.cpp",
        "components/openhvac_core/modules/telemetry/diag_link.cpp",
        "components/openhvac_core/modules/telemetry/diag_handshake_pool.cpp",
        "components/openhvac_core/modules/telemetry/boot_banner.cpp",
        "components/openhvac_core/modules/hvac/bus_monitor.cpp",
        "components/openhvac_core/modules/hvac/bus_plan.cpp",
        "components/openhvac_core/modules/hvac/hvac_config.cpp",
        "components/openhvac_core/modules/hvac/uart_sandbox.cpp",
        "components/openhvac_core/modules/setup/setup_state.cpp",
        "components/openhvac_core/modules/commands/core_commands.cpp",
        "components/openhvac_core/modules/utils/system_info.cpp",
        "components/openhvac_core/modules/utils/system_health.cpp",
        "components/openhvac_core/modules/utils/console_uart.cpp",
        "tests/cpp/stubs/diag_server_mock.cpp",
    ]
    return sources


def run_cpp_unit_tests(verbose: bool = False) -> int:
    """
    Compile and execute all host C++ unit tests.
    Returns 0 on success, non-zero on failure.
    """
    sources = get_test_sources()
    include_flags = [
        "-Itests/cpp",
        "-Itests/cpp/stubs",
        "-Icomponents/openhvac_core",
        "-Icomponents/openhvac_core/modules",
    ]
    compiler_flags = [
        "-std=c++17",
        "-Wall",
        "-Wextra",
        "-Wno-unused-parameter",
        "-DOPENHVAC_ENABLE_FLIGHT_LOG=1",
    ]

    # Verify all source files exist
    for src in sources:
        if not (REPO_ROOT / src).is_file():
            log_error(f"Missing required test source file: {src}")
            return 1

    # Check for local host C++ compiler
    host_compiler = shutil.which("g++") or shutil.which("clang++")

    if host_compiler:
        log_info(f"Using host compiler: {host_compiler}")
        output_bin = REPO_ROOT / ".build" / "tests" / "host_sil_tests"
        output_bin.parent.mkdir(parents=True, exist_ok=True)

        compile_cmd = (
            [host_compiler]
            + compiler_flags
            + include_flags
            + [str(REPO_ROOT / s) for s in sources]
            + ["-o", str(output_bin)]
        )

        log_info("Compiling Host SIL unit test suite...")
        res = subprocess.run(compile_cmd, cwd=str(REPO_ROOT))
        if res.returncode != 0:
            log_error("Compilation failed!")
            return res.returncode

        log_info("Executing Host SIL unit test suite...")
        run_res = subprocess.run([str(output_bin)], cwd=str(REPO_ROOT))
        return run_res.returncode

    # Fallback to Docker containerized execution
    docker_cli = shutil.which("docker")
    if not docker_cli:
        log_error("Neither a local C++ compiler (g++/clang++) nor Docker was found in PATH.")
        log_error("Please install Docker Desktop or GCC to run C++ unit tests.")
        return 1

    docker_image = f"{DEFAULT_DOCKER_IMAGE}:{DEFAULT_ESPHOME_TAG}"
    log_info(f"Executing Host SIL unit tests inside Docker ({docker_image})...")

    # Command string executed inside the container
    inner_cmd = (
        f"g++ {' '.join(compiler_flags)} {' '.join(include_flags)} "
        f"{' '.join(sources)} -o /tmp/host_sil_tests && /tmp/host_sil_tests"
    )

    docker_cmd = [
        "docker",
        "run",
        "--rm",
        "-v",
        f"{REPO_ROOT}:/workspace",
        "-w",
        "/workspace",
        "--entrypoint",
        "/bin/sh",
        docker_image,
        "-c",
        inner_cmd,
    ]

    try:
        res = subprocess.run(docker_cmd, cwd=str(REPO_ROOT))
        return res.returncode
    except Exception as e:
        log_error(f"Failed to execute Docker test runner: {e}")
        return 1


def main() -> None:
    parser = argparse.ArgumentParser(
        description="LinkerLabs OpenHVAC Host SIL C++ Unit Test Runner"
    )
    parser.add_argument(
        "-v",
        "--verbose",
        action="store_true",
        help="Enable verbose test output",
    )
    args = parser.parse_args()

    exit_code = run_cpp_unit_tests(verbose=args.verbose)
    sys.exit(exit_code)


if __name__ == "__main__":
    main()
