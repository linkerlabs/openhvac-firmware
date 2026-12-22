#include "esphome/core/defines.h"
#include "boot_qualifier.h"
#include "../utils/timer_math.h"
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
    case QualificationFailureReason::OTA_COMPONENT_FAILED:  return "OTA Component Failed";
    case QualificationFailureReason::WIFI_COMPONENT_FAILED: return "Wi-Fi Not Connected Yet";
    case QualificationFailureReason::WIFI_CANNOT_ASSOCIATE: return "Wi-Fi Cannot Associate (own SSID visible)";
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
  // External Network Carrier (Tolerates temporary home router reboots via extended probation).
  // Before the ceiling only a connection commits. At the ceiling the Wi-Fi gate decides from what the radio saw.
  if (!m.wifi_component_ready) {
    // Never provisioned, setup hotspot up, OTA transport healthy: the upload came through the hotspot, the radio is proven.
    if (m.wifi_gate == WifiGateVerdict::SETUP_AP_OK) {
      return QualificationFailureReason::NONE;
    }
    if (m.uptime_ms >= ota_constants::EXTENDED_PROBATION_MAX_MS) {
      if (m.wifi_gate == WifiGateVerdict::CANNOT_ASSOCIATE) {
        return QualificationFailureReason::WIFI_CANNOT_ASSOCIATE;
      }
      if (wifi_gate_allows_commit(m.wifi_gate)) {
        return QualificationFailureReason::NONE;
      }
    }
    return QualificationFailureReason::WIFI_COMPONENT_FAILED;
  }
  return QualificationFailureReason::NONE;
}

bool is_boot_qualified(const BootQualificationMetrics &m) {
  return evaluate_boot_qualification(m) == QualificationFailureReason::NONE;
}

bool is_critical_qualification_failure(QualificationFailureReason r) {
  switch (r) {
    case QualificationFailureReason::WIFI_CANNOT_ASSOCIATE:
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

bool is_ota_transport_ready(bool component_registered, bool component_failed, bool app_setup_complete) {
  return component_registered && !component_failed && app_setup_complete;
}

const Component *BootQualifier::s_ota_component = nullptr;
uint16_t BootQualifier::s_ota_port = 0;

void BootQualifier::register_ota_component(const Component *component, uint16_t port) {
  s_ota_component = component;
  s_ota_port = port;
}

BootQualificationMetrics BootQualifier::gather_metrics(
    uint32_t uptime_ms,
    uint32_t max_loop_delta_ms,
    bool is_wifi_connected,
    uint16_t wifi_assoc_ms) {
  BootQualificationMetrics m{};
  m.uptime_ms = uptime_ms;
  m.max_loop_delta_ms = max_loop_delta_ms;

  bool wifi_proven = (is_wifi_connected || (wifi_assoc_ms > 0)) && !FaultInjector::is_wifi_blackout_active();

#ifdef USE_ESP32
  // 1. ESPHome core infrastructure state. OTA transport: the native OTA component (port 3232) is registered, not marked
  // failed (its listen socket is created in setup(); any failure there calls mark_failed()) and setup is complete. The
  // former "no error LED" test is gone on purpose: ESPHome raises that flag for a Wi-Fi or API outage too, which says
  // nothing about the OTA server.
  m.ota_component_ready = is_ota_ready_now();
#if defined(USE_WIFI)
  m.wifi_component_ready = (wifi::global_wifi_component != nullptr) &&
                           !wifi::global_wifi_component->is_failed() &&
                           wifi_proven;
#else
  m.wifi_component_ready = wifi_proven;
#endif

  // 2. Memory caps (byte-addressable internal DRAM; plain MALLOC_CAP_INTERNAL also counts IRAM-only 32-bit memory malloc cannot use)
  m.min_free_dram = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  m.largest_free_block = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);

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

  // 4. Wi-Fi gate evidence (what ESPHome's scans and the disconnect event showed)
  m.wifi_evidence = WifiGateObserver::snapshot(wifi_proven);
  m.wifi_evidence.ota_transport_ok = m.ota_component_ready;
  m.wifi_gate = evaluate_wifi_gate(m.wifi_evidence);

  return m;
}

bool BootQualifier::is_ota_ready_now() {
#ifdef USE_ESP32
  const Component *ota = s_ota_component;
  return is_ota_transport_ready(ota != nullptr, ota != nullptr && ota->is_failed(), esphome::App.is_setup_complete());
#else
  return true;
#endif
}

// ------------------------------------------------------------------------------
// Scorecard throttle (extended probation evaluates every 5 s; the console must not repeat the same card)
// ------------------------------------------------------------------------------
ScorecardAction ScorecardThrottle::next(QualificationFailureReason failure, WifiGateVerdict gate, uint32_t uptime_ms) {
  const bool final_outcome = failure == QualificationFailureReason::NONE || is_critical_qualification_failure(failure);
  const bool changed = !this->has_printed_ || failure != this->last_failure_ || gate != this->last_gate_;
  if (final_outcome || changed) {
    this->has_printed_ = true;
    this->last_failure_ = failure;
    this->last_gate_ = gate;
    this->last_status_ms_ = uptime_ms;
    return ScorecardAction::FULL;
  }
  if (has_elapsed(uptime_ms, this->last_status_ms_, ota_constants::PROBATION_STATUS_INTERVAL_MS)) {
    this->last_status_ms_ = uptime_ms;
    return ScorecardAction::STATUS_LINE;
  }
  return ScorecardAction::NONE;
}

void ScorecardThrottle::reset() {
  *this = ScorecardThrottle{};
}

void BootQualifier::log_probation_status(QualificationFailureReason failure, uint32_t uptime_ms) {
  char buf[96];
  snprintf(buf, sizeof(buf), "[OTA] Probation waiting: %s, %u s\n", qualification_failure_reason_to_str(failure),
           static_cast<unsigned>(uptime_ms / 1000));
  console_uart::write(buf);
  fflush(stdout);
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

static bool s_scorecard_printed = false;

bool BootQualifier::consume_scorecard_printed() {
  const bool printed = s_scorecard_printed;
  s_scorecard_printed = false;
  return printed;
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

  // Gate 1: OTA Transport
  bool g1_pass = m.ota_component_ready;
  if (g1_pass) {
    snprintf(buf, sizeof(buf), "  [Gate 1] OTA Transport     : PASS (OTA component registered, not failed, port %u)\n",
             static_cast<unsigned>(s_ota_port));
  } else {
    snprintf(buf, sizeof(buf), "  [Gate 1] OTA Transport     : FAIL (OTA component missing, failed or setup incomplete)\n");
  }
  console_uart::write(buf);

  // Gate 2: Loop Scheduler
  bool g2_pass = m.max_loop_delta_ms < ota_constants::MAX_LOOP_DELTA_MS;
  snprintf(buf, sizeof(buf), "  [Gate 2] Loop Scheduler    : %s (Max latency: %ums %s %ums ceiling)\n",
           g2_pass ? "PASS" : "FAIL",
           static_cast<unsigned>(m.max_loop_delta_ms),
           g2_pass ? "<" : ">=",
           static_cast<unsigned>(ota_constants::MAX_LOOP_DELTA_MS));
  console_uart::write(buf);

  // Gate 3: Internal DRAM
  bool g3_pass = (m.min_free_dram >= ota_constants::MIN_FREE_DRAM) &&
                 (m.largest_free_block >= ota_constants::MIN_LARGEST_BLOCK);
  snprintf(buf, sizeof(buf), "  [Gate 3] Internal DRAM     : %s (Min free: %uKB, largest block: %uKB)\n",
           g3_pass ? "PASS" : "FAIL",
           static_cast<unsigned>(m.min_free_dram / 1024),
           static_cast<unsigned>(m.largest_free_block / 1024));
  console_uart::write(buf);

  // Gate 4: Task Stack Margin
  bool g4_pass = m.stack_headroom_bytes >= ota_constants::MIN_STACK_HEADROOM;
  snprintf(buf, sizeof(buf), "  [Gate 4] Task Stack Margin : %s (loopTask headroom: %uB %s %uB limit)\n",
           g4_pass ? "PASS" : "FAIL",
           static_cast<unsigned>(m.stack_headroom_bytes),
           g4_pass ? ">=" : "<",
           static_cast<unsigned>(ota_constants::MIN_STACK_HEADROOM));
  console_uart::write(buf);

  // Gate 5: Wi-Fi link (connection, or the gate's verdict from the scan evidence at the probation ceiling)
  const bool at_ceiling = m.uptime_ms >= ota_constants::EXTENDED_PROBATION_MAX_MS;
  const char *g5_state = "WAIT";
  if (m.wifi_component_ready || m.wifi_gate == WifiGateVerdict::SETUP_AP_OK ||
      (at_ceiling && wifi_gate_allows_commit(m.wifi_gate))) {
    g5_state = "PASS";
  } else if (at_ceiling && m.wifi_gate == WifiGateVerdict::CANNOT_ASSOCIATE) {
    g5_state = "FAIL";
  }
  if (m.wifi_component_ready) {
    // Connected: the scan evidence (APs seen, own SSID, last disconnect reason) only matters when there is no link.
    snprintf(buf, sizeof(buf), "  [Gate 5] Wi-Fi Link        : %s (connected)\n", g5_state);
  } else {
    snprintf(buf, sizeof(buf), "  [Gate 5] Wi-Fi Link        : %s (%s | APs seen: %u, own SSID seen: %s, last reason: %u)\n",
             g5_state, wifi_gate_verdict_to_str(m.wifi_gate), static_cast<unsigned>(m.wifi_evidence.ap_count),
             m.wifi_evidence.own_ssid_seen ? "yes" : "no", static_cast<unsigned>(m.wifi_evidence.last_reason));
  }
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
  s_scorecard_printed = true;
}

}  // namespace openhvac_core
}  // namespace esphome
