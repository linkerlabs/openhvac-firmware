#include "openhvac_core.h"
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
#include "modules/ota_slot_manager.h"
#include "modules/openhvac_descriptor.h"
#include "modules/hvac_config.h"

#include <cstdio>
#include <cstring>
#include <cctype>
#include "esphome/core/log.h"
#include "esphome/core/hal.h"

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

void OpenHVACCore::set_uart_port(int port) {
#ifdef USE_ESP32
  this->bus_monitor_.init(static_cast<uart_port_t>(port));
#endif
}

void OpenHVACCore::set_board_profile(const std::string &name, const std::string &rev) {
  this->identity_.compiled_name = name;
  this->identity_.compiled_rev = rev;
  this->identity_.board_name = name;

  int maj = 1, min = 0;
  const char *p = rev.c_str();
  while (*p && !isdigit((unsigned char)*p)) p++;
  if (*p && sscanf(p, "%d.%d", &maj, &min) >= 1) {
    this->identity_.compiled_rev_major = static_cast<uint8_t>(maj);
    this->identity_.compiled_rev_minor = static_cast<uint8_t>(min);
    this->identity_.rev_major = static_cast<uint8_t>(maj);
    this->identity_.rev_minor = static_cast<uint8_t>(min);
  }
}

void OpenHVACCore::set_hvac_library(const std::string &integration, const std::string &ver) {
  this->hvac_integration_ = integration;
  this->hvac_lib_version_ = ver;
}

void OpenHVACCore::set_diagnostic_tags(const std::string &tags) {
  this->telemetry_.set_diagnostic_tags(tags);
}

std::string OpenHVACCore::get_hvac_lib_summary() const {
  if (this->hvac_lib_version_.empty() || this->hvac_lib_version_ == "native") {
    return this->hvac_integration_ + " (native)";
  }
  return this->hvac_integration_ + " @" + this->hvac_lib_version_;
}

void OpenHVACCore::init_hardware_identity() {
  this->identity_.resolve(this->hw_);
}

void OpenHVACCore::setup() {
  this->boot_time_ = millis();

#ifdef USE_ESP32
  // 1. Silicon Lifecycle & Failsafe Boot Window (RTC reset reason & BOOT-pin hold)
  this->radio_mode_ = SystemLifecycle::setup(OPENHVAC_PIN_STATUS_LED, this->radio_mode_);

  // 2. Hardware Identity & Silicon Provisioning Verification
  this->init_hardware_identity();
  if (this->hw_ == nullptr) {
    this->hw_ = &BoardResolver::get();
  }

  // 2a. Stall gate for unprovisioned silicon (halts immediately to protect physical hardware)
  ProvisioningGuard::halt_if_unprovisioned(OPENHVAC_PIN_STATUS_LED);

  // 2b. Execute autonomous self-calibration if triggered
  if (this->radio_mode_ == RadioMode::NO_RADIO_CAL) {
    this->cal_result_ = FactoryCalibration::execute_self_calibration(this->hw_, OPENHVAC_PIN_STATUS_LED);
  }

  // 3. Power Rail Monitor & Level-Shifter Hardware
  this->power_monitor_.setup(this->hw_);

  // 4. Physical HVAC UART Bus & NVS Protocol Recipe
  this->bus_monitor_.setup(this->uart_, this);
#endif

  // 5. Observability: Climate State & Driver Logger Interceptors
  this->telemetry_.setup(this->climate_, *this);

  // 6. Announce Unified Diagnostic & Identity Banner
  this->dump_boot_banner(false);
}

void OpenHVACCore::notify_ac_bus_detected() {
  if (!g_boot_diag.ac_bus_detected) {
    g_boot_diag.ac_bus_detected = true;
    g_boot_diag.ac_response_ms = static_cast<uint16_t>(millis() - this->boot_time_);
    finalize_boot_diagnostics();
    BootBanner::dump_hvac_connected(*this, this->diag_server_.is_client_connected() ? &this->diag_server_ : nullptr);
  }
}

void OpenHVACCore::dump_boot_banner(bool is_tcp) {
  if (is_tcp) {
    BootBanner::dump(*this, &this->diag_server_);
  } else {
    BootBanner::dump(*this, nullptr);
  }
}

void OpenHVACCore::loop() {
  uint32_t now = millis();
  if (this->last_loop_iteration_ms_ > 0) {
    this->last_loop_time_ms_ = now - this->last_loop_iteration_ms_;
    if (this->last_loop_time_ms_ > this->max_loop_time_ms_) {
      this->max_loop_time_ms_ = this->last_loop_time_ms_;
    }
  }
  this->last_loop_iteration_ms_ = now;

#ifdef USE_ESP32
  // 1. Executive Lifecycle: Network association, RF voltage dip, 30s stability rollback commit
  SystemLifecycle::loop(now, *this);

  // 2. Physical HVAC Comm Bus: UART statistics & autonomous polarity self-healing
  this->bus_monitor_.loop(this->boot_time_);

  // 3. Out-of-band Diagnostic Server: Socket polling, client handshake, sniffer draining
  this->diag_server_.loop(*this, this->bus_monitor_, this->telemetry_);

  // 4. Observability: Periodic 10s health telemetry (emitted when verbose debug is active)
  this->telemetry_.loop(now, *this);
#endif
}

}  // namespace openhvac_core
}  // namespace esphome
