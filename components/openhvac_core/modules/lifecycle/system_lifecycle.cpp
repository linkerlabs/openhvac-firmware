#include "system_lifecycle.h"
#include "ota_slot_manager.h"
#include "system_rtc_store.h"
#include "../utils/console_uart.h"
#include "../../openhvac_config.h"
#include "../hardware/openhvac_hal.h"
#include "../diagnostics/fault_injector.h"
#include "esphome/core/hal.h"
#include <cstdio>
#include <cstring>

#ifdef USE_ESP32
#include <esp_system.h>
#include <esp_attr.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_app_desc.h>
#endif

namespace esphome {
namespace openhvac_core {

// Single unified RTC Fast RAM structure across the entire openhvac_core platform
#ifdef USE_ESP32
RTC_NOINIT_ATTR SystemRtcStore s_system_rtc;
#else
SystemRtcStore s_system_rtc{};
#endif

// Previous boot's uptime, latched once in init(); plain RAM on purpose (re-latched every boot)
static uint32_t s_prev_uptime_latched_s = 0;

void reset_system_rtc() {
  s_system_rtc = {};
  s_prev_uptime_latched_s = 0;
}

void SystemLifecycle::setup(bool image_is_new) {
  this->boot_time_ = millis();
#ifdef USE_ESP32
  this->init(get_running_firmware_token(), image_is_new);
#else
  (void) image_is_new;
#endif
}

// Single reset-reason table: brief text for lifecycle state, verbose text for banners/telemetry.
struct ResetReasonText {
  const char *brief;
  const char *verbose;
};

static ResetReasonText reset_reason_text(uint8_t reason_code) {
  switch (static_cast<esp_reset_reason_t>(reason_code)) {
    case ESP_RST_POWERON:   return {"Power On", "POWER_ON (Cold Boot)"};
    case ESP_RST_BROWNOUT:  return {"Supply Brownout", "BROWNOUT (Rail Sag Detected)"};
    case ESP_RST_PANIC:     return {"Software Crash (Panic)", "CRASH / PANIC EXCEPTION"};
    case ESP_RST_INT_WDT:   return {"Interrupt Watchdog", "INTERRUPT WATCHDOG"};
    case ESP_RST_TASK_WDT:  return {"Task Watchdog", "TASK WATCHDOG (FreeRTOS Hang)"};
    case ESP_RST_SW:        return {"Software Reboot", "SOFTWARE REBOOT"};
    case ESP_RST_DEEPSLEEP: return {"Deep Sleep Wakeup", "DEEP_SLEEP"};
    case ESP_RST_EXT:       return {"External Pin Reset", "UNKNOWN / OTHER"};
    default:                return {"Standard Boot", "UNKNOWN / OTHER"};
  }
}

const char *lifecycle_state_to_string(LifecycleState state) {
  switch (state) {
    case LifecycleState::BOOT_INIT:          return "Boot Init";
    case LifecycleState::TRIAL_QUALIFYING:   return "Trial Qualifying";
    case LifecycleState::COMMITTED_STABLE:   return "Committed Stable";
    case LifecycleState::SAFE_RECOVERY:      return "Safe Recovery";
    case LifecycleState::DEGRADED_OPERATION: return "Degraded (Fault/Mismatch)";
    case LifecycleState::ROLLBACK_TRIGGERED: return "Rollback Triggered";
    default:                                 return "Unknown";
  }
}

LifecycleState evaluate_lifecycle_state(
    LifecycleState current_state,
    const OtaBootState &ota_state,
    bool is_hardware_safe
) {
  if (current_state == LifecycleState::ROLLBACK_TRIGGERED) {
    return LifecycleState::ROLLBACK_TRIGGERED;
  }
  if (current_state == LifecycleState::SAFE_RECOVERY) {
    return LifecycleState::SAFE_RECOVERY;
  }
  if (ota_state.is_trial && !ota_state.is_stable) {
    return LifecycleState::TRIAL_QUALIFYING;
  }
  if (!is_hardware_safe) {
    return LifecycleState::DEGRADED_OPERATION;
  }
  return LifecycleState::COMMITTED_STABLE;
}

const char *SystemLifecycle::get_state_name() const {
  return lifecycle_state_to_string(this->state_);
}

void SystemLifecycle::init(uint32_t current_token, bool image_is_new) {
  this->ota_state_ = {};
  this->wifi_boot_ = {};
  this->rollback_count_ = 0;
  this->loop_settled_ = false;
  this->state_ = LifecycleState::BOOT_INIT;
  this->probation_checkpoint_logged_ = false;
  this->last_probation_eval_ms_ = 0;
  this->seal_reason_ = "";
  this->wifi_verdict_ = WifiGateVerdict::NO_EVIDENCE;
  this->wifi_evidence_ = WifiGateEvidence{};
  this->wifi_connected_last_ = false;

  this->reset_info_.reason = esp_reset_reason();
  this->reset_info_.description = reset_reason_text(this->reset_info_.raw_code()).brief;

  // Latch the previous boot's last uptime BEFORE anything below can touch the RTC field and before poll_runtime()
  // starts overwriting it with this boot's live uptime. The latch is constant for the whole boot, also across an
  // image change (OTA): the fresh-image branch below clears the live field, but the latch is already taken.
  s_prev_uptime_latched_s = (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) ? s_system_rtc.live_uptime_sec : 0;

  bool is_fresh_image = (s_system_rtc.magic != OPENHVAC_RTC_MAGIC || s_system_rtc.firmware_token != current_token);

  if (is_fresh_image) {
    // Maiden flight of a newly flashed OTA image, manual slot swap, or cold power-on.
    // Preserve active trial latch or unacknowledged rollback state if set prior to this boot.
    bool keep_trial = (s_system_rtc.magic == OPENHVAC_RTC_MAGIC && s_system_rtc.trial_active == 1);
    uint32_t fallback = (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) ? s_system_rtc.fallback_address : 0;
    uint32_t prev_rollback_count = (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) ? s_system_rtc.rollback_count : 0;
    uint32_t prev_pending_alert = (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) ? s_system_rtc.pending_alert : 0;
    uint32_t prev_fail_code = (s_system_rtc.magic == OPENHVAC_RTC_MAGIC) ? s_system_rtc.last_fail_reset_code : 0;
    // Hand-over notes written by the previous boot (possibly of another image) must survive the image change:
    // a manual revert and an OTA rejection are exactly the cases where the next boot runs a different image.
    const bool had_notes = (s_system_rtc.magic == OPENHVAC_RTC_MAGIC);
    // revert_pending: 1 (requested by the swap) becomes 2 (applied to this image, awaiting delivery); a 2 written by an
    // earlier image belongs to that image and is dropped. Anything else is garbage from an older layout.
    const uint32_t prev_revert_pending = had_notes ? s_system_rtc.revert_pending : 0;
    // trial_seen / rollback_counted are appended fields: an RTC written by an older image holds garbage there.
    const uint32_t prev_trial_seen = (had_notes && s_system_rtc.trial_seen == 1) ? 1 : 0;
    const uint32_t prev_rollback_counted = (had_notes && s_system_rtc.rollback_counted == 1) ? 1 : 0;
    const uint32_t prev_rejection_pending = had_notes ? s_system_rtc.rejection_pending : 0;
    char prev_rejection_reason[sizeof(s_system_rtc.rejection_reason)] = {};
    char prev_rejection_brand[sizeof(s_system_rtc.rejection_found_brand)] = {};
    if (had_notes && prev_rejection_pending == 1) {
      memcpy(prev_rejection_reason, s_system_rtc.rejection_reason, sizeof(prev_rejection_reason) - 1);
      memcpy(prev_rejection_brand, s_system_rtc.rejection_found_brand, sizeof(prev_rejection_brand) - 1);
    }

    s_system_rtc.magic = OPENHVAC_RTC_MAGIC;
    s_system_rtc.firmware_token = current_token;
    s_system_rtc.brownout_count = (this->reset_info_.reason == ESP_RST_BROWNOUT) ? 1 : 0;
    s_system_rtc.boot_count = 1;
    // A fresh image starts at 0, or 1 when this very boot follows a crash-class reset (see is_unstable_reset()).
    s_system_rtc.unstable_reboot_count = is_unstable_reset(this->reset_info_.reason) ? 1 : 0;
    s_system_rtc.live_uptime_sec = 0;
    s_system_rtc.trial_active = keep_trial ? 1 : 0;
    s_system_rtc.fallback_address = fallback;
    s_system_rtc.rollback_count = prev_rollback_count;
    s_system_rtc.pending_alert = prev_pending_alert;
    s_system_rtc.last_fail_reset_code = prev_fail_code;
    s_system_rtc.revert_pending = (prev_revert_pending == 1) ? 2 : 0;
    s_system_rtc.trial_seen = prev_trial_seen;
    s_system_rtc.rollback_counted = prev_rollback_counted;
    s_system_rtc.rejection_pending = (prev_rejection_pending == 1) ? 1 : 0;
    memcpy(s_system_rtc.rejection_reason, prev_rejection_reason, sizeof(prev_rejection_reason));
    memcpy(s_system_rtc.rejection_found_brand, prev_rejection_brand, sizeof(prev_rejection_brand));
  } else {
    // Normal warm restart, crash recovery, or watchdog reboot of the same firmware image.
    if (s_system_rtc.trial_seen > 1) s_system_rtc.trial_seen = 0;
    if (s_system_rtc.rollback_counted > 1) s_system_rtc.rollback_counted = 0;
    if (s_system_rtc.revert_pending > 2) s_system_rtc.revert_pending = 0;
    s_system_rtc.boot_count++;
    if (this->reset_info_.reason == ESP_RST_BROWNOUT) {
      s_system_rtc.brownout_count++;
      // Clean Architecture: Brownout is an external electrical power fault, NOT a software execution bug.
      // Do NOT increment unstable_reboot_count. Electrical dips must never trigger false OTA rollbacks
      // or false Option 2 Safe Recovery lockdowns.
    } else if (is_unstable_reset(this->reset_info_.reason)) {
      // Only crash-class resets (panic, watchdogs) count toward Safe Recovery. A planned reboot (OTA, the HA restart
      // button, App.safe_reboot(), a slot swap) or a power cycle says nothing about the image's health.
      s_system_rtc.unstable_reboot_count++;
    }
  }

  bool is_trial = false;
  bool otadata_trial = false;  // the running image is PENDING_VERIFY / NEW in otadata (not just the RTC latch of a swap)
#ifdef USE_ESP32
  // 1. Inspect running partition OTA state directly from otadata
  const esp_partition_t *running = esp_ota_get_running_partition();
  esp_ota_img_states_t ota_state = ESP_OTA_IMG_UNDEFINED;
  if (running != nullptr) {
    esp_ota_get_state_partition(running, &ota_state);
  }

  // Check if current boot is an active post-OTA maiden flight awaiting verification
  if (ota_state == ESP_OTA_IMG_PENDING_VERIFY || ota_state == ESP_OTA_IMG_NEW) {
    is_trial = true;
    otadata_trial = true;
  }
#endif
  if (OtaSlotManager::is_trial_active()) {
    is_trial = true;
  }

  if (is_trial) {
    this->ota_state_.is_trial = true;
    this->ota_state_.is_stable = false;
    this->state_ = LifecycleState::TRIAL_QUALIFYING;
  } else {
    // Normal boot: image was already committed stable on a previous session
    this->ota_state_.is_trial = false;
    this->ota_state_.is_stable = true;
    if (s_system_rtc.unstable_reboot_count >= ota_constants::UNSTABLE_BOOT_THRESHOLD) {
      // Option 2 (Safe Baseline Recovery): Predictable recovery, NO partition hopping
      this->state_ = LifecycleState::SAFE_RECOVERY;
      fputs("\n======================================================================\n"
            " [RECOVERY MODE] Consecutive crashes on stable image detected!\n"
            " Entering Safe Recovery: peripheral polling bypassed, OTA listening.\n"
            " NO partition hopping initiated.\n"
            "======================================================================\n\n", stdout);
      fflush(stdout);
    } else {
      this->state_ = LifecycleState::COMMITTED_STABLE;
    }
  }

  // 2. Was this boot reached by a rollback? Strict rollback: while an image is PENDING_VERIFY the bootloader rolls back on
  // the FIRST reset of any kind, so a trial image never gets a second boot and there is nothing to count here. A rollback
  // is detected on the boot of the OLD image, from the RTC alert (a qualification failure the trial image wrote itself) or
  // from otadata (the other slot is INVALID / ABORTED) for a new image: reason "reset_during_trial" when no RTC alert.
  RollbackDetectionResult rb = OtaSlotManager::detect_rollback(image_is_new, otadata_trial, is_fresh_image);
  this->rollback_count_ = OtaSlotManager::get_rollback_count();
  this->rollback_unreported_ = rb.has_rolled_back && rb.unreported;
  this->trial_extended_sent_ = false;
  if (is_trial) {
    // A reset before the commit means the bootloader rolls this image back; the boot of the old image finds this flag.
    OtaSlotManager::mark_trial_boot();
  }
  if (rb.has_rolled_back) {
    this->ota_state_.is_rolled_back = true;
    this->state_ = LifecycleState::ROLLBACK_TRIGGERED;
    this->failed_slot_ = rb.failed_slot;
    this->failed_ver_ = rb.failed_version;
    this->rollback_reason_ = rb.reason;
    OtaSlotManager::cancel_trial_rollback();  // Clear latch so future boots are not falsely tainted
  }
}

void SystemLifecycle::loop(uint32_t now, bool is_hardware_safe, bool is_wifi_connected) {
  // 0. Loop execution duration profiling & high-water mark
  this->loop_profile_.tick(now);

  // Clear setup burst jitter after settlement threshold (e.g. 5000ms)
  if (!this->loop_settled_ && (now - this->boot_time_ >= ota_constants::LOOP_SETTLE_MS)) {
    this->loop_profile_.reset_max();
    this->loop_settled_ = true;
  }

  // 1. 30-Second Stability Rollback Qualification (only for active OTA trials)
  poll_runtime(now - this->boot_time_, is_hardware_safe, is_wifi_connected);

  // 2. Update formal Lifecycle State via pure FSM evaluator
  this->state_ = evaluate_lifecycle_state(this->state_, this->ota_state_, is_hardware_safe);
}

OtaRollbackEvent SystemLifecycle::get_rollback_event(const char *running_slot) const {
  OtaRollbackEvent evt;
  if (!this->failed_slot_.empty()) evt.failed_slot = this->failed_slot_.c_str();
  if (!this->failed_ver_.empty()) evt.failed_ver = this->failed_ver_.c_str();
  if (running_slot != nullptr) evt.reverted_slot = running_slot;
  if (!this->rollback_reason_.empty()) evt.reason = this->rollback_reason_.c_str();
  evt.rollback_count = this->rollback_count_;
  return evt;
}

void SystemLifecycle::poll_runtime(uint32_t uptime_ms, bool is_hardware_safe, bool is_wifi_connected) {
  s_system_rtc.live_uptime_sec = uptime_ms / 1000;
  this->wifi_connected_last_ = is_wifi_connected;

  auto gather_metrics = [&]() {
    return BootQualifier::gather_metrics(uptime_ms, this->loop_profile_.max_duration_ms, is_wifi_connected,
                                         this->wifi_boot_.assoc_ms);
  };

  // Mid-trial checkpoint log at 15s (only during active trial probation)
  if (this->ota_state_.is_trial && !this->ota_state_.is_stable) {
    if (!this->probation_checkpoint_logged_ && uptime_ms >= (ota_constants::PROBATION_MS / 2)) {
      this->probation_checkpoint_logged_ = true;
      BootQualificationMetrics cp = gather_metrics();
      BootQualifier::log_checkpoint(cp, OtaSlotManager::get_running_partition_name());
    }
  }

  // 1. Qualify and commit active post-OTA trial via the 5-gate supervisor. Before the extended ceiling (300 s) only a
  // connection commits; at the ceiling the Wi-Fi gate decides from the scan evidence (commit on a wrong password or an
  // absent router, condemn when the own SSID is visible but unreachable, keep waiting when nothing was seen). A condemned
  // image rolls back inside process_trial_qualification(); "no evidence" stays on trial and a reset rolls it back.
  if (this->ota_state_.is_trial && !this->ota_state_.is_stable) {
    if (uptime_ms >= ota_constants::PROBATION_MS) {
      // Throttle probation evaluation to once every 5 seconds (5000ms)
      if (this->last_probation_eval_ms_ == 0 ||
          (uptime_ms - this->last_probation_eval_ms_ >= ota_constants::PROBATION_RETRY_INTERVAL_MS)) {
        this->last_probation_eval_ms_ = uptime_ms;

        BootQualificationMetrics m = gather_metrics();
        this->wifi_evidence_ = m.wifi_evidence;
        this->wifi_verdict_ = m.wifi_gate;
        QualificationFailureReason failure = OtaSlotManager::process_trial_qualification(m);

        if (failure == QualificationFailureReason::NONE) {
          this->ota_state_.is_stable = true;
          this->state_ = LifecycleState::COMMITTED_STABLE;
          // Connected: the plain probation. Otherwise the Wi-Fi gate committed at the ceiling (router_absent / credentials_changed).
          this->seal_reason_ = m.wifi_component_ready ? "probation_passed" : wifi_gate_verdict_to_str(m.wifi_gate);

          if (this->stability_callback_) {
            StabilityQualifiedEvent evt{uptime_ms, OtaSlotManager::get_running_partition_name()};
            evt.reason = this->seal_reason_;
            evt.wifi_gate = wifi_gate_verdict_to_str(m.wifi_gate);
            this->stability_callback_(evt);
          }
        } else if (is_critical_qualification_failure(failure)) {
          this->ota_state_.is_rolled_back = true;
          this->state_ = LifecycleState::ROLLBACK_TRIGGERED;
        }
        // Non-critical (Wi-Fi not connected yet, or no evidence at the ceiling): stays on trial; commits as soon as Wi-Fi works.
        // Once per trial, the first time the probation passed without a commit, tell Home Assistant it will take longer.
        if (failure != QualificationFailureReason::NONE && !is_critical_qualification_failure(failure) &&
            !this->trial_extended_sent_) {
          this->trial_extended_sent_ = true;
          if (this->trial_extended_callback_) {
            TrialExtendedEvent ext;
            ext.slot = OtaSlotManager::get_running_partition_name();
            ext.wifi_gate = wifi_gate_verdict_to_str(m.wifi_gate);
            ext.ceiling_s = static_cast<uint16_t>(ota_constants::EXTENDED_PROBATION_MAX_MS / 1000);
            this->trial_extended_callback_(ext);
          }
        }
      }
    }
  }

  // 2. Reset reboot failsafe counter once stable runtime threshold is achieved AND network proof-of-life confirmed
  bool wifi_proven = is_wifi_connected || (this->wifi_boot_.assoc_ms > 0);
  if (uptime_ms >= ota_constants::PROBATION_MS && wifi_proven) {
    if (s_system_rtc.unstable_reboot_count > 0) {
      s_system_rtc.unstable_reboot_count = 0;
      fputs("[SYSTEM] Stable runtime threshold reached (30s). Reboot failsafe counter reset.\n", stdout);
      fflush(stdout);
    }
    if (this->state_ == LifecycleState::SAFE_RECOVERY) {
      this->state_ = LifecycleState::COMMITTED_STABLE;
      fputs("[SYSTEM] Safe Recovery cleared after reaching stable runtime.\n", stdout);
      fflush(stdout);
      if (this->recovery_cleared_callback_) {
        this->recovery_cleared_callback_(OtaSlotManager::get_running_partition_name(), uptime_ms / 1000);
      }
    }
  }
}

bool SystemLifecycle::is_recovery_override() const {
  if (this->radio_mode_ == RadioMode::RECOVERY_OVERRIDE) return true;
  return is_rtc_recovery_override();
}

bool SystemLifecycle::is_rtc_recovery_override() {
  return s_system_rtc.magic == OPENHVAC_RTC_MAGIC &&
         s_system_rtc.unstable_reboot_count >= ota_constants::UNSTABLE_BOOT_THRESHOLD;
}

uint32_t SystemLifecycle::get_boot_count() {
  return s_system_rtc.magic == OPENHVAC_RTC_MAGIC ? s_system_rtc.boot_count : 1;
}

uint32_t SystemLifecycle::get_brownout_count() {
  return s_system_rtc.magic == OPENHVAC_RTC_MAGIC ? s_system_rtc.brownout_count : 0;
}

uint32_t SystemLifecycle::get_unstable_reboot_count() {
  return s_system_rtc.magic == OPENHVAC_RTC_MAGIC ? s_system_rtc.unstable_reboot_count : 0;
}

uint32_t SystemLifecycle::get_prev_uptime_sec() {
  return s_prev_uptime_latched_s;
}

uint32_t SystemLifecycle::get_firmware_token() {
  return s_system_rtc.magic == OPENHVAC_RTC_MAGIC ? s_system_rtc.firmware_token : 0;
}

uint32_t SystemLifecycle::get_running_firmware_token() {
#ifdef USE_ESP32
  const esp_app_desc_t *app_desc = esp_app_get_description();
  if (app_desc != nullptr) {
    return (static_cast<uint32_t>(app_desc->app_elf_sha256[0]) << 24) |
           (static_cast<uint32_t>(app_desc->app_elf_sha256[1]) << 16) |
           (static_cast<uint32_t>(app_desc->app_elf_sha256[2]) << 8)  |
           (static_cast<uint32_t>(app_desc->app_elf_sha256[3]));
  }
  return 0;
#else
  return OPENHVAC_RTC_MAGIC;
#endif
}

void SystemLifecycle::record_wifi_connected(uint16_t assoc_ms, int8_t rssi) {
  this->wifi_boot_.assoc_ms = assoc_ms;
  this->wifi_boot_.initial_rssi = rssi;
}

LifecycleSnapshot SystemLifecycle::snapshot() const {
  LifecycleSnapshot s;
  s.reset_reason = this->get_reset_reason();
  s.reset_code = this->get_reset_reason_code();
  s.boot_count = get_boot_count();
  s.brownout_count = get_brownout_count();
  s.unstable_reboots = get_unstable_reboot_count();
  s.prev_uptime_s = get_prev_uptime_sec();
  s.wifi_assoc_ms = this->get_wifi_assoc_ms();
  s.initial_rssi = this->get_initial_rssi();
  s.no_radio = this->is_no_radio_mode();
  s.recovery_override = this->is_recovery_override();
  s.ota_trial = this->is_ota_trial();
  s.ota_rolled_back = this->is_ota_rolled_back();
  s.boot_stable = this->is_boot_marked_stable();
  s.rollback_pending = OtaSlotManager::is_rollback_pending();
  s.trial_remaining_s = this->get_trial_remaining_s();
  s.rollback_count = OtaSlotManager::get_rollback_count();
  s.running_slot = OtaSlotManager::get_running_partition_name();
  s.failed_slot = this->failed_slot_.c_str();
  s.failed_ver = this->failed_ver_.c_str();
  s.rollback_reason = this->rollback_reason_.c_str();
  s.seal_reason = this->seal_reason_;
  if (this->ota_state_.is_trial) {
    // Live while on trial (the evidence moves as scans and disconnects arrive); frozen at the seal otherwise.
    WifiGateEvidence ev = this->wifi_evidence_;
    WifiGateVerdict verdict = this->wifi_verdict_;
    if (!this->ota_state_.is_stable) {
      ev = WifiGateObserver::snapshot(this->wifi_connected_last_ || this->wifi_boot_.assoc_ms > 0);
      ev.ota_transport_ok = BootQualifier::is_ota_ready_now();
      verdict = evaluate_wifi_gate(ev);
    }
    s.wifi_gate = wifi_gate_verdict_to_str(verdict);
    s.wifi_aps = ev.ap_count;
    s.wifi_own_ssid_seen = ev.own_ssid_seen;
    s.wifi_last_reason = ev.last_reason;
  }
  s.loop_ms = this->get_loop_time_ms();
  s.max_loop_ms = this->get_max_loop_time_ms();
  return s;
}

bool SystemLifecycle::seal_trial_for_ota(uint32_t uptime_ms) {
  if (!this->ota_state_.is_trial || this->ota_state_.is_stable) {
    return false;
  }
  if (!OtaSlotManager::commit_stable_slot()) {
    return false;  // otadata already points at another image: nothing may be sealed any more
  }
  this->ota_state_.is_stable = true;
  this->state_ = LifecycleState::COMMITTED_STABLE;
  this->seal_reason_ = "ota_started";
  if (s_system_rtc.unstable_reboot_count > 0) {
    s_system_rtc.unstable_reboot_count = 0;
  }
  fputs("[OTA] Update started while the running image was on probation: sealed VALID first (seal reason ota_started).\n",
        stdout);
  fflush(stdout);
  if (this->stability_callback_) {
    StabilityQualifiedEvent evt{uptime_ms, OtaSlotManager::get_running_partition_name()};
    evt.reason = this->seal_reason_;
    // The live verdict: wifi_verdict_ is only set when the probation is evaluated (at 30 s), so an update that starts
    // earlier would otherwise report `no_evidence` while Wi-Fi is connected.
    this->wifi_verdict_ = this->live_wifi_verdict();
    evt.wifi_gate = wifi_gate_verdict_to_str(this->wifi_verdict_);
    this->stability_callback_(evt);
  }
  return true;
}

WifiGateVerdict SystemLifecycle::live_wifi_verdict() const {
  WifiGateEvidence ev = WifiGateObserver::snapshot(this->wifi_connected_last_ || this->wifi_boot_.assoc_ms > 0);
  ev.ota_transport_ok = BootQualifier::is_ota_ready_now();
  return evaluate_wifi_gate(ev);
}

uint16_t SystemLifecycle::get_trial_remaining_s(uint32_t now_ms) const {
  if (!this->ota_state_.is_trial || this->ota_state_.is_stable) {
    return 0;
  }
  uint32_t current = (now_ms > 0) ? now_ms : millis();
  uint32_t elapsed = (current >= this->boot_time_) ? (current - this->boot_time_) : 0;
  if (elapsed >= ota_constants::PROBATION_MS) {
    return 0;
  }
  uint32_t remaining_ms = ota_constants::PROBATION_MS - elapsed;
  return static_cast<uint16_t>((remaining_ms + 999) / 1000);
}

const char *reset_reason_str(uint8_t reason_code) {
  return reset_reason_text(reason_code).verbose;
}

}  // namespace openhvac_core
}  // namespace esphome
