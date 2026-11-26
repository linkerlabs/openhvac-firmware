#include "openhvac_core.h"
#include "modules/diagnostics/fault_injector.h"
#include "openhvac_config.h"
#include "modules/telemetry/boot_banner.h"
#include "modules/hardware/provisioning_guard.h"
#include "modules/hardware/factory_calibration.h"
#include "modules/lifecycle/system_lifecycle.h"
#include "modules/utils/system_info.h"
#include "modules/power/power_monitor.h"
#include "modules/hvac/bus_monitor.h"
#include "modules/telemetry/diag_server.h"
#include "modules/telemetry/telemetry_streamer.h"
#include "modules/events/openhvac_events.h"
#include "modules/lifecycle/ota_slot_manager.h"
#include "modules/hardware/openhvac_descriptor.h"
#include "modules/hvac/hvac_config.h"

#include <cstdio>
#include <cstring>
#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include "esphome/components/wifi/wifi_component.h"

namespace esphome {
namespace openhvac_core {

static const char *const TAG = "openhvac.core";

// ==============================================================================
// 1. ESPHome Component Lifecycle Hooks
// ==============================================================================

void OpenHVACCore::setup() {
#ifdef USE_ESP32
  FaultInjector::init();
  FaultInjector::on_setup_stage();
  this->bootstrap_hardware();
  this->wire_subsystems();
  this->dispatch_boot_verdicts();
#endif
}

void OpenHVACCore::loop() {
#ifdef USE_ESP32
  uint32_t now = millis();
  FaultInjector::on_loop_tick(now, this->lifecycle_.is_safe_recovery());

  // 1. Executive Hardware & Silicon Lifecycle Pacing
  this->power_monitor_.loop();
  bool is_safe = this->is_hardware_safe();
  bool is_wifi = this->is_wifi_connected();
  this->lifecycle_.loop(now, is_safe, is_wifi);

  // 2. Wi-Fi Association & Post-RF Rail Voltage Sampling (One-shot)
  this->handle_wifi_association(now);

  // 3. Physical HVAC Comm Bus & Sniffer Draining (Bypassed in Safe Recovery)
  if (!this->lifecycle_.is_safe_recovery()) {
    this->bus_monitor_.loop(this->lifecycle_.get_boot_time());
    if (this->diag_server_.is_client_connected()) {
      this->bus_monitor_.drain_to(this->diag_server_);
    }
    this->diag_server_.loop();
  }

  // 4. Observability & Periodic Health Telemetry
  this->telemetry_.loop(now, *this);

  // 5. Asynchronous Event Dispatcher
  this->event_dispatcher_.dispatch_power_fault(this->power_monitor_.as_event(), now);
  this->event_dispatcher_.loop(now);

  // 6. Physical Status LED Priority Tick
  this->update_status_led(now, is_wifi, is_safe);
#endif
}

// ==============================================================================
// 2. Setup Phase Orchestrators
// ==============================================================================

void OpenHVACCore::bootstrap_hardware() {
#ifdef USE_ESP32
  // 1. Anchor immutable binary inventory descriptor in .rodata
  anchor_openhvac_descriptor();

  // 2. Silicon Lifecycle & Failsafe Boot Window (RTC reset reason & BOOT-pin hold)
  this->lifecycle_.setup(OPENHVAC_PIN_STATUS_LED, RadioMode::NORMAL_WIFI);

  // 3. Hardware Identity & Silicon Provisioning Verification
  this->identity_.resolve();
  const BoardProfile *hw = this->identity_.get_profile();

  // 4. Stall gate for unprovisioned silicon (halts immediately to protect physical hardware)
  ProvisioningGuard::halt_if_unprovisioned(OPENHVAC_PIN_STATUS_LED);

  // 5. Execute autonomous self-calibration if triggered
  if (this->lifecycle_.is_no_radio_mode()) {
    FactoryCalibration::execute_self_calibration(hw, OPENHVAC_PIN_STATUS_LED);
  }

  // 6. Power Rail Monitor & Level-Shifter Hardware
  this->power_monitor_.setup(hw);

  // 7. Status LED Physical Indicator Initializer
  this->status_led_.setup(OPENHVAC_PIN_STATUS_LED);
  this->status_led_.set_ota_trial(this->lifecycle_.is_ota_trial());
  this->status_led_.set_hardware_fault(!this->is_hardware_safe());
#endif
}

void OpenHVACCore::wire_subsystems() {
#ifdef USE_ESP32
  // 1. Bus Frame Snoop Callback: activity wink, boot flight log, & verbose telemetry
  this->bus_monitor_.set_frame_callback([this](const BusFrameEvent &e) {
    if (e.dir == BusDirection::RX) {
      this->status_led_.trigger_activity_wink(e.timestamp_ms);
    }
    this->telemetry_.record_bus_frame(e.timestamp_ms, bus_direction_str(e.dir), e.data, e.len);
    if (this->telemetry_.is_verbose_debug()) {
      this->telemetry_.log_uart_frame(bus_direction_str(e.dir), e.data, e.len);
    }
  });

  // 2. HVAC Online Latched Confirmation: banner & bus link dispatch
  this->bus_monitor_.set_hvac_online_callback([this](const HvacOnlineEvent &) {
    DiagServer *diag = this->diag_server_.is_client_connected() ? &this->diag_server_ : nullptr;
    BootBanner::dump_hvac_connected(*this, diag);
    this->event_dispatcher_.dispatch_bus_link({true, false, event_defaults::HVAC_ONLINE});
  });

  this->bus_monitor_.setup();

  // 3. Out-of-band Diagnostic Server on-connect snapshot
  this->diag_server_.set_on_connect([this](DiagServer &stream) {
    BootBanner::dump(*this, &stream);
    this->telemetry_.dump_flight_log(stream);
    this->bus_monitor_.clear_pending();
  });

  // 4. Observability: Climate State & Driver Logger Interceptors
  this->telemetry_.setup(&this->diag_server_);

  // 5. Wire Lifecycle & Bus Callbacks to Event Dispatcher
  this->lifecycle_.set_stability_callback([this](const StabilityQualifiedEvent &e) {
    this->status_led_.set_ota_trial(false);
    this->event_dispatcher_.dispatch_stability_sealed(e.active_slot, e.uptime_ms / 1000);
  });

  this->lifecycle_.set_recovery_cleared_callback([this](const char *slot, uint32_t uptime_s) {
    this->event_dispatcher_.dispatch_safe_recovery_cleared(slot, uptime_s);
  });

  this->bus_monitor_.set_link_callback([this](const BusLinkEvent &e) {
    this->event_dispatcher_.dispatch_bus_link(e);
  });
#endif
}

void OpenHVACCore::dispatch_boot_verdicts() {
  if (this->lifecycle_.is_ota_trial()) {
    const char *slot = this->ota_manager_.get_running_partition_name();
    std::string ver = system_info::get_firmware_version();
    uint16_t probation_s = ota_constants::PROBATION_S;
    uint32_t boot_cnt = SystemLifecycle::get_boot_count();
    this->event_dispatcher_.dispatch_trial_started({slot, ver.c_str(), probation_s, boot_cnt});
  }

  if (this->lifecycle_.is_safe_recovery()) {
    const char *slot = this->ota_manager_.get_running_partition_name();
    uint32_t crashes = SystemLifecycle::get_unstable_reboot_count();
    const char *reason = this->lifecycle_.get_reset_reason();
    this->event_dispatcher_.dispatch_safe_recovery_entered({slot, crashes, reason, true});
  }

  if (this->lifecycle_.is_ota_rolled_back()) {
    const char *failed_slot = this->lifecycle_.get_failed_slot().empty()
                                  ? event_defaults::SLOT_OTA_1
                                  : this->lifecycle_.get_failed_slot().c_str();
    const char *failed_ver = this->lifecycle_.get_failed_ver().empty()
                                 ? event_defaults::UNKNOWN
                                 : this->lifecycle_.get_failed_ver().c_str();
    const char *reason = this->lifecycle_.get_rollback_reason().empty()
                             ? event_defaults::BOOTLOOP_DETECTED
                             : this->lifecycle_.get_rollback_reason().c_str();
    uint32_t rb_cnt = this->lifecycle_.get_rollback_count();
    this->event_dispatcher_.dispatch_rollback(
        {failed_slot, failed_ver, this->ota_manager_.get_running_partition_name(), reason, rb_cnt});
  }

  if (this->identity_.is_profile_mismatch()) {
    this->event_dispatcher_.dispatch_profile_mismatch(
        {this->identity_.compiled.name.c_str(), this->identity_.board_name.c_str()});
  }

  // Announce Unified Diagnostic & Identity Banner
  BootBanner::dump(*this, nullptr);
}

// ==============================================================================
// 3. Loop Task Handlers & State Predicates
// ==============================================================================

void OpenHVACCore::handle_wifi_association(uint32_t now) {
#ifdef USE_ESP32
  if (this->wifi_rf_sampled_ || !this->is_wifi_connected()) {
    return;
  }

  this->wifi_rf_sampled_ = true;
  uint16_t assoc_ms = static_cast<uint16_t>(now - this->lifecycle_.get_boot_time());
  int8_t rssi = static_cast<int8_t>(wifi::global_wifi_component->wifi_rssi());
  this->lifecycle_.record_wifi_connected(assoc_ms, rssi);

  this->power_monitor_.sample_post_rf();
  this->diag_server_.init(ports::DIAG_SERVER);

  // Announce Wi-Fi connection marker on UART0 console
  BootBanner::dump_wifi_connected(*this, nullptr);
#endif
}

void OpenHVACCore::update_status_led(uint32_t now, bool is_wifi_connected, bool is_hardware_safe) {
#ifdef USE_ESP32
  this->status_led_.set_wifi_connected(is_wifi_connected);
  this->status_led_.set_hardware_fault(!is_hardware_safe);
  this->status_led_.set_bus_fault(this->bus_monitor_.is_bus_fault());
  this->status_led_.tick(now);
#endif
}

bool OpenHVACCore::is_hardware_safe() const {
  return !this->identity_.is_profile_mismatch() && !this->power_monitor_.is_fault();
}

bool OpenHVACCore::is_wifi_connected() const {
#ifdef USE_ESP32
  return wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected();
#else
  return false;
#endif
}

}  // namespace openhvac_core
}  // namespace esphome
