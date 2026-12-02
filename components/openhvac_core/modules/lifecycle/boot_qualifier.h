#pragma once

#include <string>
#include <cstdint>
#include <cstddef>
#include "../../openhvac_config.h"
#include "wifi_gate.h"

namespace esphome {
class Component;
namespace openhvac_core {

// 5-Gate Router-Independent Boot Qualification Model
// Gates: 1 OTA transport, 2 loop scheduler, 3 internal DRAM, 4 task stack, 5 Wi-Fi link (see wifi_gate.h).
// (The former "boot stability" gate counted consecutive trial reboots; the bootloader rolls a trial back on the very first
// reset, so it could never trip and was removed together with its scorecard line.)
struct BootQualificationMetrics {
  uint32_t uptime_ms{0};
  bool ota_component_ready{false};
  bool wifi_component_ready{false};     // station connected (or association proven this boot) and driver not failed
  WifiGateVerdict wifi_gate{WifiGateVerdict::NO_EVIDENCE};
  WifiGateEvidence wifi_evidence{};     // what the verdict was derived from (scorecard / telemetry)
  uint32_t max_loop_delta_ms{0};
  size_t min_free_dram{0};
  size_t largest_free_block{0};
  uint32_t stack_headroom_bytes{0};
};

enum class QualificationFailureReason : uint8_t {
  NONE = 0,
  UPTIME_SUBTHRESHOLD,
  OTA_COMPONENT_FAILED,
  WIFI_COMPONENT_FAILED,   // not connected yet: waits (non-critical) until the probation ceiling
  WIFI_CANNOT_ASSOCIATE,   // at the ceiling: own SSID visible, no connection, not a wrong-password reason (critical)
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

// Gate 1: the ESPHome OTA component exists (registered by the generated code), is not marked failed (its listen socket
// on port 3232 is created in setup() and any failure there calls mark_failed()), and application setup completed.
bool is_ota_transport_ready(bool component_registered, bool component_failed, bool app_setup_complete);

// What the console prints for one probation evaluation.
enum class ScorecardAction : uint8_t { NONE = 0, FULL, STATUS_LINE };

// Pure decision: the full scorecard when the verdict (failure reason or Wi-Fi gate verdict) differs from the last printed
// one and at the final commit / condemn; otherwise at most a one-line status every PROBATION_STATUS_INTERVAL_MS.
// The evaluation cadence is not affected, only the printing.
class ScorecardThrottle {
 public:
  ScorecardAction next(QualificationFailureReason failure, WifiGateVerdict gate, uint32_t uptime_ms);
  void reset();

 private:
  bool has_printed_{false};
  QualificationFailureReason last_failure_{QualificationFailureReason::NONE};
  WifiGateVerdict last_gate_{WifiGateVerdict::NO_EVIDENCE};
  uint32_t last_status_ms_{0};
};

class BootQualifier {
 public:
  // Gate 1 right now (registered, not failed, setup complete); also used for the live telemetry verdict.
  static bool is_ota_ready_now();

  // Registers the ESPHome native OTA component (called by the generated code, see __init__.py). `component` is
  // esphome::Component (only forward-declared here: this header needs no ESPHome includes).
  static void register_ota_component(const Component *component, uint16_t port);
  static uint16_t ota_port() { return s_ota_port; }

  // Gather metrics from FreeRTOS, ESPHome App, and lwIP
  static BootQualificationMetrics gather_metrics(
      uint32_t uptime_ms,
      uint32_t max_loop_delta_ms,
      bool is_wifi_connected,
      uint16_t wifi_assoc_ms = 0);

  // Diagnostic logging with stack-safe fputs
  static void log_checkpoint(const BootQualificationMetrics &m, const char *running_slot);
  static void log_probation_status(QualificationFailureReason failure, uint32_t uptime_ms);  // one line, < 96 B
  static void log_scorecard(const BootQualificationMetrics &m, QualificationFailureReason failure, const char *running_slot);
  // True once after a full scorecard was printed (a ~0.9 KB console burst): the core delays the health box by a second.
  static bool consume_scorecard_printed();

 private:
  static const Component *s_ota_component;
  static uint16_t s_ota_port;
};

}  // namespace openhvac_core
}  // namespace esphome
