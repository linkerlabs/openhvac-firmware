#include "system_lifecycle.h"
#include "boot_banner.h"
#include "boot_diagnostics.h"
#include "../openhvac_core.h"
#include "../openhvac_config.h"
#include "esphome/components/wifi/wifi_component.h"
#include <cstdio>

#ifdef USE_ESP32
#include <esp_system.h>
#include <esp_attr.h>
#include <esp_partition.h>
#include <esp_ota_ops.h>

#if defined(USE_ARDUINO) && defined(CONFIG_APP_ROLLBACK_ENABLE)
// Defer Arduino's automatic early-boot rollback cancellation.
// Guarantees OpenHVAC's 30-second stable runtime supervisor qualifies the update.
extern "C" bool verifyRollbackLater() {
  return true;
}
#endif

// Survives software reboots, task watchdogs, and brief supply dips without flash wear
RTC_NOINIT_ATTR static struct {
  uint32_t magic;
  uint32_t brownout_count;
  uint32_t boot_count;
  uint32_t unstable_reboot_count;
  uint32_t trial_active;
  uint32_t fallback_address;
} s_rtc_store;
#endif

namespace esphome {
namespace openhvac_core {

bool SystemLifecycle::boot_marked_stable_{false};
bool SystemLifecycle::wifi_rf_sampled_{false};
LifecycleState SystemLifecycle::state_{LifecycleState::BOOT_INIT};
std::string SystemLifecycle::reset_reason_str_{"Unknown"};
uint32_t SystemLifecycle::boot_time_{0};
uint32_t SystemLifecycle::last_loop_iteration_ms_{0};
uint32_t SystemLifecycle::last_loop_time_ms_{0};
uint32_t SystemLifecycle::max_loop_time_ms_{0};
RadioMode SystemLifecycle::radio_mode_{RadioMode::NORMAL_WIFI};

RadioMode SystemLifecycle::setup(int status_led_pin, RadioMode current_mode) {
  boot_time_ = millis();
#ifdef USE_ESP32
  init_boot_diagnostics_early();
  SystemLifecycle::init();
  radio_mode_ = ProvisioningGuard::evaluate_boot_window(status_led_pin, current_mode);
  return radio_mode_;
#else
  radio_mode_ = current_mode;
  return radio_mode_;
#endif
}

const char *SystemLifecycle::get_state_name() {
  switch (state_) {
    case LifecycleState::BOOT_INIT:          return "Boot Init";
    case LifecycleState::PROVISIONING_CHECK: return "Provisioning Check";
    case LifecycleState::WIFI_CONNECTING:    return "Wi-Fi Connecting";
    case LifecycleState::HVAC_DISCOVERY:     return "HVAC Discovery";
    case LifecycleState::TRIAL_QUALIFYING:   return "Trial Qualifying";
    case LifecycleState::COMMITTED_STABLE:   return "Committed Stable";
    case LifecycleState::DEGRADED_OPERATION: return "Degraded (Fault/Mismatch)";
    case LifecycleState::ROLLBACK_TRIGGERED: return "Rollback Triggered";
    default:                                 return "Unknown";
  }
}

void SystemLifecycle::init() {
  boot_marked_stable_ = false;
  wifi_rf_sampled_ = false;
  state_ = LifecycleState::BOOT_INIT;

#ifdef USE_ESP32
  if (s_rtc_store.magic != OPENHVAC_RTC_MAGIC) {
    s_rtc_store.magic = OPENHVAC_RTC_MAGIC;
    s_rtc_store.brownout_count = 0;
    s_rtc_store.boot_count = 0;
    s_rtc_store.unstable_reboot_count = 0;
    s_rtc_store.trial_active = 0;
    s_rtc_store.fallback_address = 0;
  }
  s_rtc_store.boot_count++;
  s_rtc_store.unstable_reboot_count++;

  // Check if current boot is an active trial or unverified OTA that failed to reach stable runtime
  const esp_partition_t *running = esp_ota_get_running_partition();
  esp_ota_img_states_t ota_state = ESP_OTA_IMG_UNDEFINED;
  bool is_pending_verify = (running != nullptr &&
                            esp_ota_get_state_partition(running, &ota_state) == ESP_OK &&
                            (ota_state == ESP_OTA_IMG_PENDING_VERIFY || ota_state == ESP_OTA_IMG_NEW));

  if ((s_rtc_store.trial_active == 1 || is_pending_verify) && s_rtc_store.unstable_reboot_count >= 2) {
    fputs("\n======================================================================\n"
          " [SAFETY CRITICAL] OTA TRIAL BOOTLOOP / CRASH DETECTED!\n"
          " Unstable reboot threshold exceeded during trial / verification.\n"
          " Automatically rolling back to fallback boot slot...\n"
          "======================================================================\n\n", stdout);
    fflush(stdout);

    s_rtc_store.trial_active = 0;
    s_rtc_store.unstable_reboot_count = 0;
    state_ = LifecycleState::ROLLBACK_TRIGGERED;

    // 1. Permanently condemn failing image in otadata and trigger rollback
    esp_ota_mark_app_invalid_rollback_and_reboot();

    // 2. Fallback to manual partition swap if mark_app_invalid did not reboot
    if (s_rtc_store.fallback_address != 0) {
      esp_partition_iterator_t it = esp_partition_find(
          ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, nullptr);
      const esp_partition_t *fallback_part = nullptr;
      while (it != nullptr) {
        const esp_partition_t *p = esp_partition_get(it);
        if (p != nullptr && p->address == s_rtc_store.fallback_address) {
          fallback_part = p;
          break;
        }
        it = esp_partition_next(it);
      }
      esp_partition_iterator_release(it);

      s_rtc_store.fallback_address = 0;
      if (fallback_part != nullptr) {
        esp_ota_set_boot_partition(fallback_part);
        esp_restart();
      }
    }
    s_rtc_store.fallback_address = 0;
  } else if (s_rtc_store.trial_active == 1 || is_pending_verify) {
    fputs("[SYSTEM] Booting in OTA Trial / Pending Verification mode. Awaiting 30s stable runtime threshold...\n", stdout);
    fflush(stdout);
  }

  esp_reset_reason_t reason = esp_reset_reason();
  switch (reason) {
    case ESP_RST_POWERON:   reset_reason_str_ = "Power On"; break;
    case ESP_RST_BROWNOUT:  
      reset_reason_str_ = "Supply Brownout"; 
      s_rtc_store.brownout_count++;
      break;
    case ESP_RST_TASK_WDT:  reset_reason_str_ = "Task Watchdog"; break;
    case ESP_RST_INT_WDT:   reset_reason_str_ = "Interrupt Watchdog"; break;
    case ESP_RST_PANIC:     reset_reason_str_ = "Software Crash (Panic)"; break;
    case ESP_RST_SW:        reset_reason_str_ = "Software Reboot"; break;
    default:                reset_reason_str_ = "Other (" + std::to_string(reason) + ")"; break;
  }
#else
  reset_reason_str_ = "Standard Boot";
#endif
}

void SystemLifecycle::loop(uint32_t now, OpenHVACCore &core) {
#ifdef USE_ESP32
  // 0. Loop execution duration profiling & high-water mark
  if (last_loop_iteration_ms_ > 0) {
    last_loop_time_ms_ = now - last_loop_iteration_ms_;
    if (last_loop_time_ms_ > max_loop_time_ms_) {
      max_loop_time_ms_ = last_loop_time_ms_;
    }
  }
  last_loop_iteration_ms_ = now;

  // 1. Wi-Fi Association & RF Dip Measurement
  if (!wifi_rf_sampled_ && wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected()) {
    wifi_rf_sampled_ = true;
    g_boot_diag.wifi_assoc_ms = static_cast<uint16_t>(now - boot_time_);
    g_boot_diag.initial_rssi = static_cast<int8_t>(wifi::global_wifi_component->wifi_rssi());
    g_boot_diag.v_post_rf_mv = static_cast<uint16_t>(core.power().sample_voltage() * 1000.0f);
    g_boot_diag.v_max_dip_mv = static_cast<int16_t>(g_boot_diag.v_cold_mv) - static_cast<int16_t>(g_boot_diag.v_post_rf_mv);

    core.diag().init(ports::DIAG_SERVER);

    // Proudly announce Wi-Fi connection and output machine-parseable marker on UART0
    BootBanner::dump_wifi_connected(core, nullptr);
  }

  // 2. 30-Second Stability Rollback Qualification
  bool is_hardware_safe = !core.is_profile_mismatch() && !core.power().is_fault();
  poll_runtime(now - boot_time_, is_hardware_safe);

  // 3. Update formal Lifecycle State
  if (wifi::global_wifi_component == nullptr || !wifi::global_wifi_component->is_connected()) {
    state_ = LifecycleState::WIFI_CONNECTING;
  } else if (!g_boot_diag.ac_bus_detected) {
    state_ = LifecycleState::HVAC_DISCOVERY;
  } else if (!boot_marked_stable_) {
    state_ = LifecycleState::TRIAL_QUALIFYING;
  } else if (!is_hardware_safe) {
    state_ = LifecycleState::DEGRADED_OPERATION;
  } else {
    state_ = LifecycleState::COMMITTED_STABLE;
  }
#endif
}

void SystemLifecycle::poll_runtime(uint32_t uptime_ms, bool is_hardware_safe) {
#ifdef USE_ESP32
  if (!boot_marked_stable_ && (uptime_ms >= cal_constants::STABLE_RUNTIME_MS)) {
    if (!is_hardware_safe) {
      // Defer validation while critical hardware faults or profile mismatches persist
      return;
    }

    boot_marked_stable_ = true;

    // Commit boot partition in ESP-IDF otadata sector to permanently seal rollback
    esp_err_t ota_err = esp_ota_mark_app_valid_cancel_rollback();
    if (ota_err == ESP_OK) {
      fputs("[SYSTEM] ESP-IDF OTA boot slot marked VALID and committed to otadata.\n", stdout);
      fflush(stdout);
    }

    if (s_rtc_store.unstable_reboot_count > 0) {
      s_rtc_store.unstable_reboot_count = 0;
      fputs("[SYSTEM] Stable runtime threshold reached (30s). Reboot failsafe counter reset.\n", stdout);
      fflush(stdout);
    }
    if (s_rtc_store.trial_active == 1) {
      s_rtc_store.trial_active = 0;
      s_rtc_store.fallback_address = 0;
      fputs("[SYSTEM] Slot trial confirmed stable (>30s). Boot slot permanently committed!\n", stdout);
      fflush(stdout);
    }
  }
#endif
}

bool SystemLifecycle::is_recovery_override() {
  if (radio_mode_ == RadioMode::RECOVERY_OVERRIDE) return true;
#ifdef USE_ESP32
  return s_rtc_store.unstable_reboot_count >= cal_constants::UNSTABLE_BOOT_THRESHOLD;
#else
  return false;
#endif
}

uint32_t SystemLifecycle::get_boot_count() {
#ifdef USE_ESP32
  return s_rtc_store.boot_count;
#else
  return 1;
#endif
}

uint32_t SystemLifecycle::get_brownout_count() {
#ifdef USE_ESP32
  return s_rtc_store.brownout_count;
#else
  return 0;
#endif
}

uint32_t SystemLifecycle::get_unstable_reboot_count() {
#ifdef USE_ESP32
  return s_rtc_store.unstable_reboot_count;
#else
  return 0;
#endif
}

const char *SystemLifecycle::get_reset_reason() {
  return reset_reason_str_.c_str();
}

void SystemLifecycle::arm_trial_rollback(uint32_t fallback_address) {
#ifdef USE_ESP32
  s_rtc_store.trial_active = 1;
  s_rtc_store.fallback_address = fallback_address;
  s_rtc_store.unstable_reboot_count = 0;
#endif
}

void SystemLifecycle::cancel_trial_rollback() {
#ifdef USE_ESP32
  s_rtc_store.trial_active = 0;
  s_rtc_store.fallback_address = 0;
#endif
}

bool SystemLifecycle::is_trial_active() {
#ifdef USE_ESP32
  return s_rtc_store.trial_active == 1;
#else
  return false;
#endif
}

uint32_t SystemLifecycle::get_fallback_address() {
#ifdef USE_ESP32
  return s_rtc_store.fallback_address;
#else
  return 0;
#endif
}

}  // namespace openhvac_core
}  // namespace esphome
