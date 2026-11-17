#pragma once

#include <cstdint>
#include <cstddef>

namespace esphome {
namespace openhvac_core {

class OpenHVACCore;

/**
 * DiagnosticTelemetrySnapshot captures full device identity, factory NVS authenticity,
 * firmware build metadata, and live operational diagnostic metrics.
 *
 * All fields are sourced strictly from RAM (.rodata, .bss, and memory-mapped eFuse/NVS)
 * without performing blocking SPI flash partition reads.
 */
struct DiagnosticTelemetrySnapshot {
  // 0. Resolved Silicon & OTA Verdicts
  const char *flash_status{"verified"};
  const char *fail_reason{"none"};
  const char *bus_status{"synced"};
  const char *power_status{"nominal"};
  const char *identity_status{"genuine_calibrated"};

  // 1. Silicon Identity & Factory NVS
  const char *auth_sig{""};
  bool        is_signed{false};
  const char *identity_source{"NVS"};
  const char *mfg_batch{"unknown"};
  char        mfg_year_week[16]{"unknown"};
  char        identity_crc[12]{"0x0000"};
  const char *board_name{"openhvac"};
  char        board_rev[16]{"1.0"};
  const char *hw_sku{"OH-ESP32-R10"};

  // 2. Firmware Build & Git Versioning
  const char *firmware_version{"unknown"};
  char        commit[16]{"unknown"};
  const char *branch{"main"};
  const char *active_slot{"ota_0"};
  char        driver_lib[48]{""};

  // 3. Physical HVAC Comm Bus
  const char *protocol_port{"CN105"};
  bool        cable_disconnected{false};
  bool        polarity_reversed{false};
  uint32_t    framing_errors{0};
  uint32_t    parity_errors{0};

  // 4. Power & Analog Health
  float       supply_voltage{3.3f};
  bool        power_fault{false};
  uint32_t    v_cold_mv{3300};
  int16_t     voltage_dip_mv{0};
  float       adc_divider{2.000f};
  float       internal_temp_c{0.0f};

  // 5. Silicon Stability & Lifecycle
  uint32_t    boot_count{1};
  uint32_t    brownouts{0};
  uint32_t    unstable_boots{0};
  const char *reset_reason{"Power-on / Normal"};
  bool        profile_mismatch{false};

  // 6. Network & System Headroom
  float       free_heap_kb{0.0f};
  float       min_heap_kb{0.0f};
  int8_t      wifi_rssi{-127};
  uint32_t    uptime_s{0};

  /**
   * Captures the full diagnostic snapshot from RAM buffers and subsystem accessors.
   */
  static DiagnosticTelemetrySnapshot capture(const OpenHVACCore &core);

  /**
   * Serializes the telemetry snapshot to a compact, standards-compliant JSON string.
   *
   * Zero heap allocations: Formats directly into caller-supplied buffer with strict bounds checking.
   *
   * @param buffer Destination character buffer (recommended >= 1024 bytes).
   * @param max_len Maximum capacity of destination buffer.
   * @return Number of characters written (excluding null terminator), or 0 on error/truncation.
   */
  size_t to_json(char *buffer, size_t max_len) const;
};

}  // namespace openhvac_core
}  // namespace esphome
