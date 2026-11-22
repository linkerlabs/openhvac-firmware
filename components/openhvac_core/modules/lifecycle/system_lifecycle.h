#pragma once

#include <cstdint>
#include <string>
#include "../hardware/provisioning_guard.h"
#include "../events/openhvac_events.h"
#include "../utils/metric_recorder.h"

namespace esphome {
namespace openhvac_core {

#define OPENHVAC_RTC_MAGIC 0x48564143  // "HVAC" in ASCII

enum class LifecycleState : uint8_t {
  BOOT_INIT = 0,
  PROVISIONING_CHECK,
  WIFI_CONNECTING,
  HVAC_DISCOVERY,
  TRIAL_QUALIFYING,
  COMMITTED_STABLE,
  DEGRADED_OPERATION,
  ROLLBACK_TRIGGERED
};

// Cohesive OTA boot qualification state (RAM-cached, 0 SPI flash calls during runtime)
struct OtaBootState {
  bool is_trial{false};
  bool is_rolled_back{false};
  bool is_stable{false};
};

// Wi-Fi association telemetry captured during boot
struct WifiBootMetrics {
  uint16_t assoc_ms{0};
  int8_t initial_rssi{0};
};

// Silicon reset reason and hardware code (zero dynamic heap allocation)
struct ResetInfo {
  uint8_t code{0};
  const char *reason{"Standard Boot"};
};

struct LoopProfile {
  uint32_t last_iteration_ms{0};
  uint32_t last_duration_ms{0};
  uint32_t max_duration_ms{0};
  WindowedMetric<uint32_t> windowed{};

  void tick(uint32_t now) {
    if (this->last_iteration_ms > 0) {
      this->last_duration_ms = now - this->last_iteration_ms;
      if (this->last_duration_ms > this->max_duration_ms) {
        this->max_duration_ms = this->last_duration_ms;
      }
      this->windowed.record(this->last_duration_ms);
    }
    this->last_iteration_ms = now;
  }

  void reset_max() { this->max_duration_ms = 0; }
};

// Pure FSM Evaluation Functions (Functional Core)
const char *lifecycle_state_to_string(LifecycleState state);
const char *reset_reason_str(uint8_t reason_code);

// 6-Gate Router-Independent Boot Qualification Model
struct BootQualificationMetrics {
  uint32_t uptime_ms{0};
  uint32_t unstable_reboot_count{0};
  bool ota_component_ready{false};
  bool wifi_component_ready{false};
  uint32_t max_loop_delta_ms{0};
  size_t min_free_dram{0};
  size_t largest_free_block{0};
  uint32_t stack_headroom_bytes{0};
  bool is_hardware_safe{false};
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
  STACK_HEADROOM_LOW,
  HARDWARE_RAIL_FAULT
};

const char *qualification_failure_reason_to_str(QualificationFailureReason reason);
QualificationFailureReason evaluate_boot_qualification(const BootQualificationMetrics &m);
bool is_boot_qualified(const BootQualificationMetrics &m);
bool is_critical_qualification_failure(QualificationFailureReason r);

LifecycleState evaluate_lifecycle_state(
    LifecycleState current_state,
    const OtaBootState &ota_state,
    bool is_hardware_safe
);

bool evaluate_stability_qualification(
    const OtaBootState &ota_state,
    uint32_t uptime_ms,
    bool is_hardware_safe,
    bool is_wifi_connected = true
);

class SystemLifecycle {
 public:
  SystemLifecycle() = default;

  // Early boot supervisor: initializes diagnostics, decodes reset reason, and evaluates boot-pin window
  RadioMode setup(int status_led_pin, RadioMode current_mode);

  // Initializes RTC memory, decodes reset reason, and tracks consecutive boots
  void init();

  // Cooperative main loop tick: profiles loop execution and qualifies boot slot stability (> 30s)
  void loop(uint32_t now, bool is_hardware_safe = true, bool is_wifi_connected = true);

  // Status & Telemetry accessors
  LifecycleState get_state() const { return this->state_; }
  const char *get_state_name() const;
  void poll_runtime(uint32_t uptime_ms, bool is_hardware_safe = true, bool is_wifi_connected = true);
  BootQualificationMetrics gather_qualification_metrics(uint32_t uptime_ms, bool is_hardware_safe, bool is_wifi_connected = true) const;
  const char *get_reset_reason() const { return this->reset_info_.reason; }
  uint8_t get_reset_reason_code() const { return this->reset_info_.code; }
  const ResetInfo &get_reset_info() const { return this->reset_info_; }
  uint16_t get_wifi_assoc_ms() const { return this->wifi_boot_.assoc_ms; }
  int8_t get_initial_rssi() const { return this->wifi_boot_.initial_rssi; }
  const WifiBootMetrics &get_wifi_boot_metrics() const { return this->wifi_boot_; }
  void record_wifi_connected(uint16_t assoc_ms, int8_t rssi);
  void set_stability_callback(StabilityQualifiedCallback cb) { this->stability_callback_ = std::move(cb); }

  // Silicon RTC Crash & Reboot Counters (survives soft reboots)
  static uint32_t get_boot_count();
  static uint32_t get_brownout_count();
  static uint32_t get_unstable_reboot_count();
  static uint32_t get_prev_uptime_sec();
  static uint32_t get_firmware_token();
  static uint32_t get_running_firmware_token();

#ifndef USE_ESP32
  static void reset_rtc_for_test();
  static void set_mock_firmware_token(uint32_t token);
  static void set_mock_brownout_count(uint32_t count);
#endif

  // Execution timings & profiling
  uint32_t get_boot_time() const { return this->boot_time_; }
  const LoopProfile &get_loop_profile() const { return this->loop_profile_; }
  uint32_t get_loop_time_ms() const { return this->loop_profile_.last_duration_ms; }
  uint32_t get_max_loop_time_ms() const { return this->loop_profile_.max_duration_ms; }
  MetricSnapshot<uint32_t> commit_loop_window() { return this->loop_profile_.windowed.commit_window(); }
  const MetricSnapshot<uint32_t> &get_loop_stats() const { return this->loop_profile_.windowed.published(); }
  void reset_max_loop_time() { this->loop_profile_.reset_max(); }

  // Radio & Recovery Modes
  RadioMode get_radio_mode() const { return this->radio_mode_; }
  bool is_no_radio_mode() const { return this->radio_mode_ == RadioMode::NO_RADIO_CAL; }
  bool is_recovery_override() const;
  static bool is_rtc_recovery_override();

  // OTA Trial & Rollback status (evaluated once at boot, cached in RAM)
  bool is_ota_trial() const { return this->ota_state_.is_trial; }
  bool is_ota_rolled_back() const { return this->ota_state_.is_rolled_back; }
  bool is_boot_marked_stable() const { return this->ota_state_.is_stable; }
  const OtaBootState &get_ota_boot_state() const { return this->ota_state_; }
  const std::string &get_failed_slot() const { return this->failed_slot_; }
  const std::string &get_failed_ver() const { return this->failed_ver_; }
  const std::string &get_rollback_reason() const { return this->rollback_reason_; }
  uint32_t get_rollback_count() const { return this->rollback_count_; }
  uint16_t get_trial_remaining_s(uint32_t now_ms = 0) const;

 private:
  LifecycleState state_{LifecycleState::BOOT_INIT};
  OtaBootState ota_state_{};
  ResetInfo reset_info_{};
  WifiBootMetrics wifi_boot_{};
  uint32_t boot_time_{0};
  std::string failed_slot_{""};
  std::string failed_ver_{""};
  std::string rollback_reason_{"bootloop_detected"};
  uint32_t rollback_count_{0};
  LoopProfile loop_profile_{};
  bool loop_settled_{false};
  RadioMode radio_mode_{RadioMode::NORMAL_WIFI};
  StabilityQualifiedCallback stability_callback_{nullptr};
};

}  // namespace openhvac_core
}  // namespace esphome
