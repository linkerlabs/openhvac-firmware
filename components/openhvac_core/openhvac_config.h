#pragma once

#include <cstdint>
#include <cstddef>

namespace esphome {
namespace openhvac_core {

// ==============================================================================
// Project & Binary Identity Constants
// ==============================================================================
namespace identity {
static constexpr const char *CANONICAL_PROJECT_NAME = "openhvac";
static constexpr const char *LEGACY_PROJECT_NAME    = "linkerlabs.openhvac";
}  // namespace identity

// ==============================================================================
// Home Assistant Contract Version
// ==============================================================================
// Must equal "contract_version" in contract/ha_contract.json (tests/test_ha_contract.py
// enforces it). Bump on breaking changes to services, telemetry keys or event payloads.
static constexpr uint16_t HA_CONTRACT_VERSION = 3;

// ==============================================================================
// Network & Protocol Port Definitions
// ==============================================================================
namespace ports {
static constexpr uint16_t ESPHOME_API = 6053;      // ESPHome Native API (Client control plane)
static constexpr uint16_t ESPHOME_OTA = 3232;      // ESPHome Native OTA v2 (Supervisor flasher)
static constexpr uint16_t DIAG_SERVER = 8888;      // Live Diagnostic Bus Sniffer
static constexpr uint16_t HTTP_SERVER = 80;        // Web Server & Offline Captive Portal
}  // namespace ports

// ==============================================================================
// System Watchdogs, Timeouts & Cadences (Milliseconds)
// ==============================================================================

namespace timeouts {
static constexpr uint32_t DIAG_SERVER_WATCHDOG_MS  = 10000;  // 10s TCP sniffer inactivity watchdog
static constexpr uint32_t PERIODIC_HEALTH_DUMP_MS  = 10000; // Periodic health telemetry cadence
static constexpr uint32_t BUS_SILENT_THRESHOLD_MS  = 5000;   // 5s bus inactivity cable alert
static constexpr uint32_t BOOT_HANDSHAKE_GRACE_MS  = 30000;  // 30s cold boot grace for initial HVAC bootstrap
static constexpr uint32_t TRANSACTION_TIMEOUT_MS   = 1000;   // 1s transaction response timeout
static constexpr uint8_t  CONSECUTIVE_DROPPED_POLLS_THRESHOLD = 3; // 3 consecutive timeouts before unresponsiveness
static constexpr uint32_t FAULT_DEBOUNCE_MS        = 1000;   // 1s debounce hysteresis before declaring fault

// Event Egress Rate Limiting & Debouncing Cadences (Milliseconds)
static constexpr uint32_t DEFAULT_EGRESS_DEBOUNCE_MS = 1000;  // 1s fallback cooldown for rate limiters
static constexpr uint32_t POWER_FAULT_DEBOUNCE_MS    = 2000;  // 2s rate limit on power fault events
static constexpr uint32_t BUS_STATUS_DEBOUNCE_MS     = 1000;  // 1s rate limit on HVAC bus status events (leading edge immediate, latest wins)

// Longest wait for the console to drain before a restart (returns as soon as it is empty). A full 4 KB TX ring
// (logger tx_buffer_size, yaml/services/common.yaml) takes about 355 ms at 115200 baud.
static constexpr uint32_t CONSOLE_FLUSH_BEFORE_RESTART_MS = 400;
}  // namespace timeouts

// ==============================================================================
// Dual-OTA Trial & Boot Qualification Gate Thresholds
// ==============================================================================
namespace ota_constants {
static constexpr uint32_t PROBATION_MS            = 30000; // 30s survival window for infant mortality
static constexpr uint16_t PROBATION_S             = static_cast<uint16_t>(PROBATION_MS / 1000);  // Derived from PROBATION_MS
static constexpr uint32_t LOOP_SETTLE_MS          = 5000;  // 5s setup burst settlement window
static constexpr uint32_t MAX_LOOP_DELTA_MS       = 250;   // Max permissible single loop latency (ms)
static constexpr size_t   MIN_FREE_DRAM           = 25600; // Min historical free internal DRAM (25 KB)
static constexpr size_t   MIN_LARGEST_BLOCK       = 16384; // Min contiguous allocatable DRAM block (16 KB)
static constexpr uint32_t MIN_STACK_HEADROOM      = 1024;  // Min loopTask FreeRTOS stack headroom (bytes)
static constexpr uint32_t UNSTABLE_BOOT_THRESHOLD = 3;     // Reboots before entering Safe Baseline Recovery
static constexpr uint32_t UNSTABLE_CLEAR_MS       = 300000; // 5 min of running with Wi-Fi proven before the unstable-boot count is forgiven (a hang later than this never reaches recovery); never cleared while in Safe Recovery
static constexpr uint32_t EXTENDED_PROBATION_MAX_MS    = 300000; // 5 min maximum extended probation for Wi-Fi recovery
static constexpr uint32_t PROBATION_STATUS_INTERVAL_MS = 60000; // one-line status cadence while waiting (scorecard only on change)
static constexpr uint32_t PROBATION_RETRY_INTERVAL_MS = 5000;   // 5s evaluation throttle during extended probation
}  // namespace ota_constants

// ==============================================================================
// Hardware Health, Bus Noise & Voltage Anomaly Thresholds
// ==============================================================================
namespace thresholds {
static constexpr int32_t  RF_SAG_WARNING_MV        = 250; // Post-RF connection voltage dip threshold (mV)
static constexpr uint32_t MAX_FRAMING_ERRORS_NOISE = 10;  // Threshold to classify bus as noisy
}  // namespace thresholds

namespace led_timings {
static constexpr uint32_t RX_WINK_DURATION_MS      = 20;  // Subtle optical wink on HVAC packet RX (ms)
static constexpr uint32_t WIFI_WAIT_HALF_MS        = 500;  // Waiting for Wi-Fi: this long on, then this long off (ms)
// How long a claim on the LED pin lasts without a refresh: well above one loop pass and ESPHome's 100 ms LED dispatch,
// short enough that a blocked loop (an upload over the hotspot) gets ESPHome's blink back at once.
static constexpr uint32_t PIN_CLAIM_LEASE_MS       = 500;
}  // namespace led_timings

// ==============================================================================
// Factory Calibration & Boot Failsafe Configuration
// ==============================================================================
namespace cal_constants {
static constexpr uint8_t  BOOT_PIN                = 0;     // Standard ESP32 BOOT strapping pin (GPIO0)
static constexpr uint32_t WINDOW_DURATION_MS      = 500;   // Active window duration after reset (ms)
static constexpr uint32_t HOLD_REQUIRED_MS        = 300;   // Minimum continuous LOW hold to trigger (ms)
static constexpr uint32_t SAMPLE_INTERVAL_MS      = 10;    // Polling interval during window (ms)
static constexpr uint16_t CALIBRATION_SAMPLES     = 128;   // Oversampled ADC measurements
}  // namespace cal_constants

// ==============================================================================
// Radio Mode (decided by the boot window, consumed by the lifecycle)
// ==============================================================================
enum class RadioMode : uint8_t {
  NORMAL_WIFI       = 0, // Standard operating mode (Wi-Fi enabled)
  NO_RADIO_CAL      = 1, // Factory calibration window asserted (Wi-Fi inhibited)
  RECOVERY_OVERRIDE = 2, // 3-Reboot failsafe tripped (Wi-Fi forced ON, ignoring BOOT pin)
};

// ==============================================================================
// Buffer Sizing Constants (Bytes)
// ==============================================================================
namespace buffers {
static constexpr size_t BOOT_TOKEN_LEN   = 256;
static constexpr size_t MACHINE_TOKEN_LEN = 256;
static constexpr size_t SHA256_HEX_LEN   = 65;
static constexpr size_t SHORT_SHA_LEN    = 9;
static constexpr size_t MAC_STR_LEN      = 18;
static constexpr size_t HW_BATCH_STR_LEN = 16;
}  // namespace buffers

// ==============================================================================
// Diagnostic Flight & Boot Log Buffer (Static SRAM Architecture)
// ==============================================================================
#ifndef OPENHVAC_ENABLE_FLIGHT_LOG
#define OPENHVAC_ENABLE_FLIGHT_LOG 1
#endif

namespace flight_log {
#if OPENHVAC_ENABLE_FLIGHT_LOG
// Boot capture (FlightLogBuffer): ONE static buffer that is filled once after boot and then frozen, read-only, for the rest of the
// uptime. It freezes at whichever of two limits comes FIRST:
//   1. memory: BOOT_LOG_BUFFER_SIZE bytes. A record that would not fit (with the seal banner) is cut and
//      "[BOOT LOG SEALED: CAPACITY REACHED]" is appended.
//   2. time:   BOOT_FREEZE_TIME_MS after boot, so a quiet unit does not keep a "boot" capture open for hours (it would fill with stale,
//      unrelated lines) and every diagnostic client replays a bounded window that is comparable from boot to boot.
// Sizing: bus frames are stored compactly (frame_hex.h) and an identical repeat is one short "=prev xN" line, so a unit polling
// every 2 s writes about 50 bytes per second after the first seconds (frames plus the 10 s health lines): 8 KB lasts about 2 minutes.
// 120 s therefore covers the cold boot, the handshake, the first polls and the 30 s OTA commit (flash_stability_sealed) with room
// to spare. A chattier unit (many log lines) hits the memory limit first and seals earlier; that is the intended fallback.
static constexpr size_t BOOT_LOG_BUFFER_SIZE    = 8192;    // memory limit of the boot capture (static, 8 KB)
static constexpr uint32_t BOOT_FREEZE_TIME_MS   = 120000;  // time limit of the boot capture (120 s after boot)
#else
static constexpr size_t BOOT_LOG_BUFFER_SIZE    = 0;
static constexpr uint32_t BOOT_FREEZE_TIME_MS   = 0;
#endif
}  // namespace flight_log

}  // namespace openhvac_core
}  // namespace esphome
