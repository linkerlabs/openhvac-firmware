#pragma once

#include <cstdint>
#include <string>
#include <functional>
#include "ota_slot_manager.h"
#include "lifecycle_snapshot.h"
#include "wifi_gate.h"
#include "system_rtc_store.h"
#include <esp_system.h>
#include "../../openhvac_config.h"
#include "../events/openhvac_events.h"
#include "../utils/metric_recorder.h"

namespace esphome {
namespace openhvac_core {

enum class LifecycleState : uint8_t {
  BOOT_INIT = 0,
  TRIAL_QUALIFYING,
  COMMITTED_STABLE,
  SAFE_RECOVERY,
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
  esp_reset_reason_t reason{ESP_RST_UNKNOWN};
  const char *description{"Standard Boot"};

  uint8_t raw_code() const { return static_cast<uint8_t>(this->reason); }
};

// True when a reset says the firmware itself failed: a panic, a watchdog, a CPU lock-up, or an unknown cause (unknown is
// counted so that a crash which left no reason can never hide a boot loop). NOT counted: ESP_RST_SW (esp_restart,
// App.safe_reboot(), OTA reboot, HA restart button, slot swap), ESP_RST_POWERON, ESP_RST_EXT, ESP_RST_DEEPSLEEP and the
// electrical or external causes (ESP_RST_BROWNOUT, ESP_RST_PWR_GLITCH, ESP_RST_EFUSE, ESP_RST_SDIO, ESP_RST_USB,
// ESP_RST_JTAG). Feeds unstable_reboot_count, which gates Safe Recovery.
inline bool is_unstable_reset(esp_reset_reason_t reason) {
  switch (reason) {
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
    case ESP_RST_CPU_LOCKUP:
    case ESP_RST_UNKNOWN:
      return true;
    default:
      return false;
  }
}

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

LifecycleState evaluate_lifecycle_state(
    LifecycleState current_state,
    const OtaBootState &ota_state,
    bool is_hardware_safe
);

class SystemLifecycle {
 public:
  SystemLifecycle() = default;

  // Early boot supervisor: starts the boot clock, initializes diagnostics and decodes the reset reason.
  // image_is_new: the firmware history says the running image has not been handled yet (stored SHA != running SHA).
  // The persistent otadata rollback state is accepted only then; see decide_rollback_signal().
  void setup(bool image_is_new = true);

  // Records the radio mode decided by the boot window (ProvisioningGuard, called by the platform core).
  void set_radio_mode(RadioMode mode) { this->radio_mode_ = mode; }

  // Initializes RTC memory, decodes reset reason, and tracks consecutive boots
  // Initializes boot diagnostics, RTC sanity checks, and rollback latch inspection.
  // Optional current_token parameter allows Clean Dependency Injection for test scenarios.
  void init(uint32_t current_token = get_running_firmware_token(), bool image_is_new = true);

  // Cooperative main loop tick: profiles loop execution and qualifies boot slot stability (> 30s)
  void loop(uint32_t now, bool is_hardware_safe = true, bool is_wifi_connected = true);

  // Status & Telemetry accessors
  LifecycleState get_state() const { return this->state_; }
  const char *get_state_name() const;
  void poll_runtime(uint32_t uptime_ms, bool is_hardware_safe = true, bool is_wifi_connected = true);
  const char *get_reset_reason() const { return this->reset_info_.description; }
  uint8_t get_reset_reason_code() const { return this->reset_info_.raw_code(); }
  esp_reset_reason_t get_esp_reset_reason() const { return this->reset_info_.reason; }
  const ResetInfo &get_reset_info() const { return this->reset_info_; }
  uint16_t get_wifi_assoc_ms() const { return this->wifi_boot_.assoc_ms; }
  int8_t get_initial_rssi() const { return this->wifi_boot_.initial_rssi; }
  const WifiBootMetrics &get_wifi_boot_metrics() const { return this->wifi_boot_; }
  void record_wifi_connected(uint16_t assoc_ms, int8_t rssi);
  void set_stability_callback(StabilityQualifiedCallback cb) { this->stability_callback_ = std::move(cb); }
  void set_recovery_cleared_callback(SafeRecoveryClearedCallback cb) { this->recovery_cleared_callback_ = std::move(cb); }
  // Called once per trial when PROBATION_MS passed without a commit (the Wi-Fi gate keeps waiting).
  void set_trial_extended_callback(std::function<void(const TrialExtendedEvent &)> cb) {
    this->trial_extended_callback_ = std::move(cb);
  }

  // Silicon RTC Crash & Reboot Counters (survives soft reboots)
  static uint32_t get_boot_count();
  static uint32_t get_brownout_count();
  static uint32_t get_unstable_reboot_count();
  static uint32_t get_prev_uptime_sec();
  static uint32_t get_firmware_token();
  static uint32_t get_running_firmware_token();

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
  bool is_safe_recovery() const { return this->state_ == LifecycleState::SAFE_RECOVERY; }

  // Called by the restart hooks for a restart someone asked for (HA button, API, factory reset), never for the firmware's own restarts
  // (slot swap, probation rollback). Forgives the unstable-boot count, so the next boot of this image starts with the HVAC library
  // enabled and earns its three attempts again; this is how a unit leaves Safe Recovery without a new image or a power cycle.
  static void rearm_hvac_library();

  // OTA Trial & Rollback status (evaluated once at boot, cached in RAM)
  bool is_ota_trial() const { return this->ota_state_.is_trial; }
  bool is_ota_rolled_back() const { return this->ota_state_.is_rolled_back; }
  // This boot is a rollback that device_boot has not delivered yet (stays true on every boot until it is). Feeds the
  // firmware change classification; is_ota_rolled_back() also stays true for a rollback that only awaits its ota_rollback ack.
  bool is_rollback_unreported() const { return this->rollback_unreported_; }
  bool is_boot_marked_stable() const { return this->ota_state_.is_stable; }
  const OtaBootState &get_ota_boot_state() const { return this->ota_state_; }
  const std::string &get_failed_slot() const { return this->failed_slot_; }
  const std::string &get_failed_ver() const { return this->failed_ver_; }
  const std::string &get_rollback_reason() const { return this->rollback_reason_; }
  uint32_t get_rollback_count() const { return this->rollback_count_; }
  // Rollback event payload with safe defaults for any field the bootloader/NVS did not record.
  // String pointers reference this object's storage (valid for its lifetime).
  OtaRollbackEvent get_rollback_event(const char *running_slot) const;
  uint16_t get_trial_remaining_s(uint32_t now_ms = 0) const;

  // An OTA update is about to overwrite the other slot (OTA_STARTED, before any flash write): if this image is still on
  // probation, seal it VALID now (reason "ota_started") through the same path as a normal commit (stability callback ->
  // event, status LED, recipe hook). Returns true if it sealed. Called inside ESPHome's OTA handler: stack budget in
  // ota_slot_manager.cpp (OtaCompletedGuard).
  bool seal_trial_for_ota(uint32_t uptime_ms);

  // How the image was sealed: "probation_passed", "ota_started", "router_absent" or "credentials_changed"; "" while on trial.
  const char *get_seal_reason() const { return this->seal_reason_; }
  // Wi-Fi gate (see wifi_gate.h): the verdict and evidence of the latest probation evaluation. Live while on trial.
  WifiGateVerdict get_wifi_gate_verdict() const { return this->wifi_verdict_; }
  const WifiGateEvidence &get_wifi_gate_evidence() const { return this->wifi_evidence_; }

  // Plain value copy for telemetry / banner consumers (includes the RTC-backed counters and running slot)
  LifecycleSnapshot snapshot() const;

 private:
  // The Wi-Fi gate verdict from the evidence right now (the same evaluation the `ota` slice shows while on trial).
  WifiGateVerdict live_wifi_verdict() const;
  bool trial_extended_sent_{false};
  bool rollback_unreported_{false};
  std::function<void(const TrialExtendedEvent &)> trial_extended_callback_{nullptr};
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
  bool probation_checkpoint_logged_{false};
  uint32_t last_probation_eval_ms_{0};
  const char *seal_reason_{""};
  WifiGateVerdict wifi_verdict_{WifiGateVerdict::NO_EVIDENCE};
  WifiGateEvidence wifi_evidence_{};
  bool wifi_connected_last_{false};
  RadioMode radio_mode_{RadioMode::NORMAL_WIFI};
  StabilityQualifiedCallback stability_callback_{nullptr};
  SafeRecoveryClearedCallback recovery_cleared_callback_{nullptr};
};

}  // namespace openhvac_core
}  // namespace esphome
