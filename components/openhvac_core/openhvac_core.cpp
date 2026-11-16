#include "openhvac_core.h"
#include "openhvac_config.h"
#include "modules/boot_banner.h"
#include "modules/boot_diagnostics.h"
#include "modules/provisioning_guard.h"
#include "modules/factory_calibration.h"
#include "modules/system_lifecycle.h"
#include "modules/system_info.h"
#include "modules/power_monitor.h"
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
__attribute__((used, section(".rodata.openhvac_desc")))
static const OpenHvacBinaryDescriptor G_OPENHVAC_DESCRIPTOR = {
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
    if (this->telemetry_.is_verbose_debug()) {
      this->telemetry_.log_uart_frame(bus_direction_str(e.dir), e.data, e.len);
    }
  });

  this->bus_monitor_.set_hvac_online_callback([this](const HvacOnlineEvent &) {
    DiagServer *diag = this->diag_server_.is_client_connected() ? &this->diag_server_ : nullptr;
    BootBanner::dump_hvac_connected(*this, diag);
  });

  this->bus_monitor_.setup();

  // 4b. Out-of-band Diagnostic Server on-connect snapshot
  this->diag_server_.set_on_connect([this](DiagServer &stream) {
    BootBanner::dump(*this, &stream);
    this->telemetry_.get_flight_log().dump_to(stream);
    this->bus_monitor_.dump_history_to(stream);
  });
#endif

  // 5. Observability: Climate State & Driver Logger Interceptors
  this->telemetry_.setup(&this->diag_server_);

  // 6. Announce Unified Diagnostic & Identity Banner
  BootBanner::dump(*this, nullptr);
}

void OpenHVACCore::loop() {
  uint32_t now = millis();

#ifdef USE_ESP32
  // 1. Executive Lifecycle: Loop profiling & 30s stability rollback qualification
  bool is_hardware_safe = !this->identity_.is_profile_mismatch() && !this->power_monitor_.is_fault();
  this->lifecycle_.loop(now, is_hardware_safe);

  // 2. Wi-Fi Association & RF Rail Dip Measurement
  if (!this->wifi_rf_sampled_ && wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected()) {
    this->wifi_rf_sampled_ = true;
    g_boot_diag.wifi_assoc_ms = static_cast<uint16_t>(now - this->lifecycle_.get_boot_time());
    g_boot_diag.initial_rssi = static_cast<int8_t>(wifi::global_wifi_component->wifi_rssi());
    g_boot_diag.v_post_rf_mv = static_cast<uint16_t>(this->power_monitor_.sample_voltage() * 1000.0f);
    g_boot_diag.v_max_dip_mv = static_cast<int16_t>(g_boot_diag.v_cold_mv) - static_cast<int16_t>(g_boot_diag.v_post_rf_mv);

    this->diag_server_.init(ports::DIAG_SERVER);

    // Proudly announce Wi-Fi connection and output machine-parseable marker on UART0
    BootBanner::dump_wifi_connected(*this, nullptr);
  }

  // 3. Physical HVAC Comm Bus: UART statistics & autonomous polarity self-healing
  this->bus_monitor_.loop(this->lifecycle_.get_boot_time());

  // 4. Out-of-band Diagnostic Server: Socket polling, client handshake, sniffer draining
  this->diag_server_.loop();
  if (this->diag_server_.is_client_connected()) {
    this->bus_monitor_.drain_to(this->diag_server_);
  }

  // 5. Observability: Periodic 10s health telemetry (emitted when verbose debug is active)
  this->telemetry_.loop(now, *this);
#endif
}

}  // namespace openhvac_core
}  // namespace esphome
