#include "boot_qualifier.h"
#include "../utils/console_uart.h"
#include <cstdio>
#include <cstring>
#include "system_rtc_store.h"
#include "../diagnostics/fault_injector.h"

#ifdef USE_ESP32
#include "esphome/core/application.h"
#if defined(USE_WIFI)
#include "esphome/components/wifi/wifi_component.h"
#endif
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#endif

namespace esphome {
namespace openhvac_core {

const char *qualification_failure_reason_to_str(QualificationFailureReason reason) {
  switch (reason) {
    case QualificationFailureReason::NONE:                 return "Qualified Stable";
    case QualificationFailureReason::UPTIME_SUBTHRESHOLD:   return "Uptime < 30s";
    case QualificationFailureReason::UNSTABLE_REBOOT_LOOP:  return "Crash Loop Detected";
    case QualificationFailureReason::OTA_COMPONENT_FAILED:  return "OTA Component Failed";
    case QualificationFailureReason::WIFI_COMPONENT_FAILED: return "Wi-Fi Initialization Failed";
    case QualificationFailureReason::SCHEDULER_STARVATION:  return "Main Loop Starvation (Latency Exceeded)";
    case QualificationFailureReason::DRAM_STARVATION:       return "Low Internal DRAM Headroom";
    case QualificationFailureReason::DRAM_FRAGMENTATION:    return "Severe DRAM Fragmentation";
    case QualificationFailureReason::STACK_HEADROOM_LOW:    return "Low loopTask Stack Headroom";
    default:                                                return "Unknown Failure";
  }
}

QualificationFailureReason evaluate_boot_qualification(const BootQualificationMetrics &m) {
  if (m.uptime_ms < ota_constants::PROBATION_MS) {
    return QualificationFailureReason::UPTIME_SUBTHRESHOLD;
  }
  if (m.unstable_reboot_count >= 2) {
    return QualificationFailureReason::UNSTABLE_REBOOT_LOOP;
  }
  // Silicon & Memory Integrity (Critical Fail-Fast)
  if (m.min_free_dram < ota_constants::MIN_FREE_DRAM) {
    return QualificationFailureReason::DRAM_STARVATION;
  }
  if (m.largest_free_block < ota_constants::MIN_LARGEST_BLOCK) {
    return QualificationFailureReason::DRAM_FRAGMENTATION;
  }
  if (m.stack_headroom_bytes < ota_constants::MIN_STACK_HEADROOM) {
    return QualificationFailureReason::STACK_HEADROOM_LOW;
  }
  // Scheduler Execution Latency (Critical Fail-Fast)
  if (m.max_loop_delta_ms >= ota_constants::MAX_LOOP_DELTA_MS) {
    return QualificationFailureReason::SCHEDULER_STARVATION;
  }
  // ESPHome Infrastructure
  if (!m.ota_component_ready) {
    return QualificationFailureReason::OTA_COMPONENT_FAILED;
  }
  // External Network Carrier (Tolerates temporary home router reboots via extended probation)
  if (!m.wifi_component_ready) {
    return QualificationFailureReason::WIFI_COMPONENT_FAILED;
  }
  return QualificationFailureReason::NONE;
}

bool is_boot_qualified(const BootQualificationMetrics &m) {
  return evaluate_boot_qualification(m) == QualificationFailureReason::NONE;
}

bool is_critical_qualification_failure(QualificationFailureReason r) {
  switch (r) {
    case QualificationFailureReason::UNSTABLE_REBOOT_LOOP:
    case QualificationFailureReason::OTA_COMPONENT_FAILED:
    case QualificationFailureReason::SCHEDULER_STARVATION:
    case QualificationFailureReason::DRAM_STARVATION:
    case QualificationFailureReason::DRAM_FRAGMENTATION:
    case QualificationFailureReason::STACK_HEADROOM_LOW:
      return true;
    default:
      return false;
  }
}

BootQualificationMetrics BootQualifier::gather_metrics(
    uint32_t uptime_ms,
    uint32_t unstable_reboot_count,
    uint32_t max_loop_delta_ms,
    bool is_wifi_connected,
    uint16_t wifi_assoc_ms) {
  BootQualificationMetrics m{};
  m.uptime_ms = uptime_ms;
  m.unstable_reboot_count = unstable_reboot_count;
  m.max_loop_delta_ms = max_loop_delta_ms;

  bool wifi_proven = (is_wifi_connected || (wifi_assoc_ms > 0)) && !FaultInjector::is_wifi_blackout_active();

#ifdef USE_ESP32
  // 1. ESPHome core infrastructure state
  m.ota_component_ready = (esphome::App.is_setup_complete()) &&
                          !(esphome::App.get_app_state() & STATUS_LED_ERROR);
#if defined(USE_WIFI)
  m.wifi_component_ready = (wifi::global_wifi_component != nullptr) &&
                           !wifi::global_wifi_component->is_failed() &&
                           wifi_proven;
#else
  m.wifi_component_ready = wifi_proven;
#endif

  // 2. Memory caps (Internal DRAM)
  m.min_free_dram = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
  m.largest_free_block = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);

  // 3. FreeRTOS loopTask stack watermark
  UBaseType_t stack_words = uxTaskGetStackHighWaterMark(nullptr);
  m.stack_headroom_bytes = static_cast<uint32_t>(stack_words) * sizeof(StackType_t);
#else
  m.ota_component_ready = true;
  m.wifi_component_ready = wifi_proven;
  m.min_free_dram = ota_constants::MIN_FREE_DRAM + 10000;
  m.largest_free_block = ota_constants::MIN_LARGEST_BLOCK + 5000;
  m.stack_headroom_bytes = ota_constants::MIN_STACK_HEADROOM + 1024;
#endif

  return m;
}

void BootQualifier::log_checkpoint(const BootQualificationMetrics &m, const char *running_slot) {
  char buf[128];
  snprintf(buf, sizeof(buf),
           "[OTA-PROBATION] Checkpoint at %u.%us | Slot: %s | MaxLoop: %ums | MinDRAM: %uKB | Stack: %uB\n",
           static_cast<unsigned>(m.uptime_ms / 1000),
           static_cast<unsigned>((m.uptime_ms % 1000) / 100),
           running_slot ? running_slot : "unknown",
           static_cast<unsigned>(m.max_loop_delta_ms),
           static_cast<unsigned>(m.min_free_dram / 1024),
           static_cast<unsigned>(m.stack_headroom_bytes));
  console_uart::write(buf);
  fflush(stdout);
}

void BootQualifier::log_scorecard(const BootQualificationMetrics &m, QualificationFailureReason failure, const char *running_slot) {
  char buf[128];
  console_uart::write("================================================================================\n");
  snprintf(buf, sizeof(buf), "OpenHVAC OTA Boot Qualification Scorecard (Uptime: %u.%us | Slot: %s)\n",
           static_cast<unsigned>(m.uptime_ms / 1000),
           static_cast<unsigned>((m.uptime_ms % 1000) / 100),
           running_slot ? running_slot : "unknown");
  console_uart::write(buf);
  console_uart::write("================================================================================\n");

  // Gate 1: Boot Stability
  bool g1_pass = m.unstable_reboot_count < 2;
  snprintf(buf, sizeof(buf), "  [Gate 1] Boot Stability    : %s (%u / %u unstable reboots)\n",
           g1_pass ? "PASS" : "FAIL",
           static_cast<unsigned>(m.unstable_reboot_count),
           static_cast<unsigned>(ota_constants::UNSTABLE_BOOT_THRESHOLD));
  console_uart::write(buf);

  // Gate 2: OTA Transport
  bool g2_pass = m.ota_component_ready;
  snprintf(buf, sizeof(buf), "  [Gate 2] OTA Transport     : %s (%s)\n",
           g2_pass ? "PASS" : "FAIL",
           g2_pass ? "OTA server active, component in LOOP" : "OTA component failed/unready");
  console_uart::write(buf);

  // Gate 3: Loop Scheduler
  bool g3_pass = m.max_loop_delta_ms < ota_constants::MAX_LOOP_DELTA_MS;
  snprintf(buf, sizeof(buf), "  [Gate 3] Loop Scheduler    : %s (Max latency: %ums %s %ums ceiling)\n",
           g3_pass ? "PASS" : "FAIL",
           static_cast<unsigned>(m.max_loop_delta_ms),
           g3_pass ? "<" : ">=",
           static_cast<unsigned>(ota_constants::MAX_LOOP_DELTA_MS));
  console_uart::write(buf);

  // Gate 4: Internal DRAM
  bool g4_pass = (m.min_free_dram >= ota_constants::MIN_FREE_DRAM) &&
                 (m.largest_free_block >= ota_constants::MIN_LARGEST_BLOCK);
  snprintf(buf, sizeof(buf), "  [Gate 4] Internal DRAM     : %s (Min free: %uKB, largest block: %uKB)\n",
           g4_pass ? "PASS" : "FAIL",
           static_cast<unsigned>(m.min_free_dram / 1024),
           static_cast<unsigned>(m.largest_free_block / 1024));
  console_uart::write(buf);

  // Gate 5: Task Stack Margin
  bool g5_pass = m.stack_headroom_bytes >= ota_constants::MIN_STACK_HEADROOM;
  snprintf(buf, sizeof(buf), "  [Gate 5] Task Stack Margin : %s (loopTask headroom: %uB %s %uB limit)\n",
           g5_pass ? "PASS" : "FAIL",
           static_cast<unsigned>(m.stack_headroom_bytes),
           g5_pass ? ">=" : "<",
           static_cast<unsigned>(ota_constants::MIN_STACK_HEADROOM));
  console_uart::write(buf);

  console_uart::write("--------------------------------------------------------------------------------\n");

  if (failure == QualificationFailureReason::NONE) {
    snprintf(buf, sizeof(buf), "VERDICT: ALL GATES QUALIFIED -> Slot '%s' permanently COMMITTED to flash.\n",
             running_slot ? running_slot : "unknown");
    console_uart::write(buf);
  } else {
    snprintf(buf, sizeof(buf), "VERDICT: QUALIFICATION FAILED [%s]\n",
             qualification_failure_reason_to_str(failure));
    console_uart::write(buf);
    if (is_critical_qualification_failure(failure)) {
      snprintf(buf, sizeof(buf), "ACTION: Marking slot '%s' invalid and commanding hardware rollback...\n",
               running_slot ? running_slot : "unknown");
      console_uart::write(buf);
    } else {
      console_uart::write("ACTION: Non-critical failure; remaining in extended probation.\n");
    }
  }
  console_uart::write("================================================================================\n");
  fflush(stdout);
}

}  // namespace openhvac_core
}  // namespace esphome
