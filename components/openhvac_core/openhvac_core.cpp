#include "openhvac_core.h"
#include "openhvac_config.h"
#include "modules/boot_banner.h"
#include "modules/provisioning_guard.h"
#include "modules/factory_calibration.h"
#include "modules/system_lifecycle.h"
#include "modules/system_info.h"
#include "modules/power_monitor/power_monitor.h"
#include "modules/bus_monitor.h"
#include "modules/diag_server.h"
#include "modules/telemetry_streamer.h"
#include "modules/openhvac_events.h"
#include "modules/ota_slot_manager.h"
#include "modules/openhvac_descriptor.h"
#include "modules/hvac_config.h"

#include <cstdio>
#include <cstring>
#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include "esphome/components/wifi/wifi_component.h"

namespace esphome {
namespace openhvac_core {

static const char *const TAG = "openhvac.core";

// Immutable binary inventory descriptor embedded directly in .rodata
extern const OpenHvacBinaryDescriptor G_OPENHVAC_DESCRIPTOR;
__attribute__((used, section(".rodata.openhvac_desc")))
const OpenHvacBinaryDescriptor G_OPENHVAC_DESCRIPTOR = {
    .magic            = OPENHVAC_DESC_MAGIC,
    .struct_version   = 1,
    .hw_family        = 1,
    .flags            = 0,
    .brand            = OPENHVAC_BRAND,
    .firmware_version = OPENHVAC_FIRMWARE_VERSION,
    .git_commit       = OPENHVAC_GIT_COMMIT,
    .build_date       = __DATE__,
    .build_time       = __TIME__,
};

void OpenHVACCore::setup() {
#ifdef USE_ESP32
  // Prevent GNU linker --gc-sections from discarding the binary descriptor
  asm volatile("" : : "r"(&G_OPENHVAC_DESCRIPTOR));

  // 1. Silicon Lifecycle & Failsafe Boot Window (RTC reset reason & BOOT-pin hold)
  this->lifecycle_.setup(OPENHVAC_PIN_STATUS_LED, RadioMode::NORMAL_WIFI);

  // 2. Hardware Identity & Silicon Provisioning Verification
  this->identity_.resolve();
  const BoardProfile *hw = this->identity_.get_profile();

  // 2a. Stall gate for unprovisioned silicon (halts immediately to protect physical hardware)
  ProvisioningGuard::halt_if_unprovisioned(OPENHVAC_PIN_STATUS_LED);

  // 2b. Execute autonomous self-calibration if triggered
  if (this->lifecycle_.is_no_radio_mode()) {
    FactoryCalibration::execute_self_calibration(hw, OPENHVAC_PIN_STATUS_LED);
  }

  // 3. Power Rail Monitor & Level-Shifter Hardware
  this->power_monitor_.setup(hw);

  // 4. Physical HVAC UART Bus & NVS Protocol Recipe
  this->bus_monitor_.set_frame_callback([this](const BusFrameEvent &e) {
    if (e.dir == BusDirection::RX) {
      this->status_led_.trigger_activity_wink(e.timestamp_ms);
    }
    if (this->telemetry_.is_verbose_debug()) {
      this->telemetry_.log_uart_frame(bus_direction_str(e.dir), e.data, e.len);
    }
  });

  this->bus_monitor_.set_hvac_online_callback([this](const HvacOnlineEvent &) {
    DiagServer *diag = this->diag_server_.is_client_connected() ? &this->diag_server_ : nullptr;
    BootBanner::dump_hvac_connected(*this, diag);
    this->event_dispatcher_.dispatch_bus_link({true, false, "hvac_online"});
  });

  this->bus_monitor_.setup();

  // 4b. Out-of-band Diagnostic Server on-connect snapshot
  this->diag_server_.set_on_connect([this](DiagServer &stream) {
    BootBanner::dump(*this, &stream);
    this->telemetry_.get_flight_log().dump_to(stream);
    this->bus_monitor_.dump_history_to(stream);
  });

  // 4c. High-Reliability Status LED Physical Indicator
  this->status_led_.setup(OPENHVAC_PIN_STATUS_LED);
  this->status_led_.set_ota_trial(this->lifecycle_.is_ota_trial());
  this->status_led_.set_hardware_fault(this->identity_.is_profile_mismatch() || this->power_monitor_.is_fault());
#endif

  // 5. Observability: Climate State & Driver Logger Interceptors
  this->telemetry_.setup(&this->diag_server_);
  this->event_dispatcher_.setup(this);

  // 5b. Wire Lifecycle & Bus Callbacks to Event Dispatcher
  this->lifecycle_.set_stability_callback([this](const StabilityQualifiedEvent &e) {
    this->status_led_.set_ota_trial(false);
    this->event_dispatcher_.dispatch_stability_sealed(e.active_slot, e.uptime_ms / 1000);
  });
  this->bus_monitor_.set_link_callback([this](const BusLinkEvent &e) {
    this->event_dispatcher_.dispatch_bus_link(e);
  });

  if (this->lifecycle_.is_ota_rolled_back()) {
    const char *failed_slot = this->lifecycle_.get_failed_slot().empty() ? "ota_1" : this->lifecycle_.get_failed_slot().c_str();
    const char *failed_ver = this->lifecycle_.get_failed_ver().empty() ? "unknown" : this->lifecycle_.get_failed_ver().c_str();
    const char *reason = this->lifecycle_.get_rollback_reason().empty() ? "bootloop_detected" : this->lifecycle_.get_rollback_reason().c_str();
    uint32_t rb_cnt = this->lifecycle_.get_rollback_count();
    this->event_dispatcher_.dispatch_rollback({failed_slot, failed_ver, this->ota_manager_.get_running_partition_name(), reason, rb_cnt});
  }

  if (this->identity_.is_profile_mismatch()) {
    this->event_dispatcher_.dispatch_profile_mismatch(this->identity_.compiled.name.c_str(), this->identity_.board_name.c_str());
  }

  // 6. Announce Unified Diagnostic & Identity Banner
  BootBanner::dump(*this, nullptr);
}

void OpenHVACCore::loop() {
  uint32_t now = millis();

#ifdef USE_ESP32
  // 1. Executive Lifecycle: Loop profiling & 30s stability rollback qualification
  bool is_hardware_safe = !this->identity_.is_profile_mismatch() && !this->power_monitor_.is_fault();
  bool is_wifi_connected = (wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected());
  this->lifecycle_.loop(now, is_hardware_safe, is_wifi_connected);

  // 2. Wi-Fi Association & RF Rail Dip Measurement
  if (!this->wifi_rf_sampled_ && wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected()) {
    this->wifi_rf_sampled_ = true;
    uint16_t assoc_ms = static_cast<uint16_t>(now - this->lifecycle_.get_boot_time());
    int8_t rssi = static_cast<int8_t>(wifi::global_wifi_component->wifi_rssi());
    this->lifecycle_.record_wifi_connected(assoc_ms, rssi);

    float v_post_rf = this->power_monitor_.sample_voltage();
    this->power_monitor_.record_post_rf_voltage(v_post_rf);

    this->diag_server_.init(ports::DIAG_SERVER);

    // Proudly announce Wi-Fi connection and output machine-parseable marker on UART0
    BootBanner::dump_wifi_connected(*this, nullptr);
  }

  // 3. Physical HVAC Comm Bus: UART statistics & frame observation
  this->bus_monitor_.loop(this->lifecycle_.get_boot_time());

  // 4. Out-of-band Diagnostic Server: Socket polling, client handshake, sniffer draining
  this->diag_server_.loop();
  if (this->diag_server_.is_client_connected()) {
    this->bus_monitor_.drain_to(this->diag_server_);
  }

  // 5. Observability: Periodic 10s health telemetry (emitted when verbose debug is active)
  this->telemetry_.loop(now, *this);

  // 6. Event Dispatcher: Edge-triggered health transitions & pending alerts
  this->power_monitor_.sample_voltage();
  bool in_pwr_fault = this->power_monitor_.is_fault();
  this->event_dispatcher_.dispatch_power_fault(
      {in_pwr_fault, this->power_monitor_.get_max_dip_mv(),
       static_cast<uint32_t>(this->power_monitor_.get_last_voltage() * 1000.0f),
       this->power_monitor_.get_fault_reason()},
      now);

  this->event_dispatcher_.loop(now);

  // 7. Physical Status LED: Priority Arbiter tick
  BusState b_state = this->bus_monitor_.get_state();
  bool is_bus_fault = (b_state == BusState::POLARITY_INVERTED ||
                       b_state == BusState::NOISY_OR_BAUD_FAULT ||
                       b_state == BusState::PROTOCOL_MISMATCH || 
                       b_state == BusState::CABLE_DISCONNECTED);
  this->status_led_.set_wifi_connected(is_wifi_connected);
  this->status_led_.set_hardware_fault(!is_hardware_safe);
  this->status_led_.set_bus_fault(is_bus_fault);
  this->status_led_.tick(now);
#endif
}

}  // namespace openhvac_core
}  // namespace esphome
