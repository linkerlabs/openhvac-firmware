#pragma once

#include <cstdint>

namespace esphome {
namespace openhvac_core {

/// Plain value copy of boot, reset, Wi-Fi association and OTA slot state.
/// String pointers reference SystemLifecycle-owned storage or static literals.
struct LifecycleSnapshot {
  // Reset & counters
  const char *reset_reason{"Unknown"};
  uint8_t reset_code{0};
  uint32_t boot_count{0};
  uint32_t brownout_count{0};
  uint32_t unstable_reboots{0};
  uint32_t prev_uptime_s{0};

  // Wi-Fi association captured at boot
  uint16_t wifi_assoc_ms{0};
  int8_t initial_rssi{0};

  // Radio mode
  bool no_radio{false};
  bool recovery_override{false};
  bool safe_recovery{false};

  // OTA trial / rollback
  bool ota_trial{false};
  bool ota_rolled_back{false};
  bool boot_stable{false};
  bool rollback_pending{false};
  uint16_t trial_remaining_s{0};
  uint32_t rollback_count{0};
  const char *running_slot{"ota_0"};
  const char *failed_slot{""};
  const char *failed_ver{""};
  const char *rollback_reason{""};
  const char *seal_reason{""};     // "probation_passed" | "ota_started" | "router_absent" | "credentials_changed" | ""
  const char *wifi_gate{""};       // Wi-Fi gate verdict while the boot is an OTA trial; "" otherwise
  uint16_t wifi_aps{0};            // APs the latest scan listed
  bool wifi_own_ssid_seen{false};  // the latest scan listed the configured SSID
  uint8_t wifi_last_reason{0};     // last Wi-Fi disconnect reason code

  // Loop profile
  uint32_t loop_ms{0};
  uint32_t max_loop_ms{0};
};

}  // namespace openhvac_core
}  // namespace esphome
