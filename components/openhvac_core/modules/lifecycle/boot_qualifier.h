#pragma once

#include <string>
#include <cstdint>
#include <cstddef>
#include "../../openhvac_config.h"

namespace esphome {
namespace openhvac_core {

// 5-Gate Router-Independent Boot Qualification Model
struct BootQualificationMetrics {
  uint32_t uptime_ms{0};
  uint32_t unstable_reboot_count{0};
  bool ota_component_ready{false};
  bool wifi_component_ready{false};
  uint32_t max_loop_delta_ms{0};
  size_t min_free_dram{0};
  size_t largest_free_block{0};
  uint32_t stack_headroom_bytes{0};
};

enum class QualificationFailureReason : uint8_t {
  NONE = 0,
  UPTIME_SUBTHRESHOLD,
  UNSTABLE_REBOOT_LOOP,
  OTA_COMPONENT_FAILED,
  WIFI_COMPONENT_FAILED,
  SCHEDULER_STARVATION,
  DRAM_STARVATION,
  DRAM_FRAGMENTATION,
  STACK_HEADROOM_LOW
};

// Pure decision functions
const char *qualification_failure_reason_to_str(QualificationFailureReason reason);
QualificationFailureReason evaluate_boot_qualification(const BootQualificationMetrics &m);
bool is_boot_qualified(const BootQualificationMetrics &m);
bool is_critical_qualification_failure(QualificationFailureReason r);

class BootQualifier {
 public:
  // Gather metrics from FreeRTOS, ESPHome App, and lwIP
  static BootQualificationMetrics gather_metrics(
      uint32_t uptime_ms,
      uint32_t unstable_reboot_count,
      uint32_t max_loop_delta_ms,
      bool is_wifi_connected,
      uint16_t wifi_assoc_ms = 0);

  // Diagnostic logging with stack-safe fputs
  static void log_checkpoint(const BootQualificationMetrics &m, const char *running_slot);
  static void log_scorecard(const BootQualificationMetrics &m, QualificationFailureReason failure, const char *running_slot);
};

}  // namespace openhvac_core
}  // namespace esphome
