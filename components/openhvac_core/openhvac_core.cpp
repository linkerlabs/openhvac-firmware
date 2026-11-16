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

void OpenHVACCore::set_hvac_library(const std::string &integration, const std::string &ver) {
  this->hvac_integration_ = integration;
  this->hvac_lib_version_ = ver;
}

std::string OpenHVACCore::get_hvac_lib_summary() const {
  if (this->hvac_lib_version_.empty() || this->hvac_lib_version_ == "native") {
    return this->hvac_integration_ + " (native)";
  }
  return this->hvac_integration_ + " @" + this->hvac_lib_version_;
}

void OpenHVACCore::setup() {
#ifdef USE_ESP32
  // 1. Silicon Lifecycle & Failsafe Boot Window (RTC reset reason & BOOT-pin hold)
  SystemLifecycle::setup(OPENHVAC_PIN_STATUS_LED, RadioMode::NORMAL_WIFI);

  // 2. Hardware Identity & Silicon Provisioning Verification
  this->identity_.resolve(this->hw_);
  if (this->hw_ == nullptr) {
    this->hw_ = &BoardResolver::get();
  }

  // 2a. Stall gate for unprovisioned silicon (halts immediately to protect physical hardware)
  ProvisioningGuard::halt_if_unprovisioned(OPENHVAC_PIN_STATUS_LED);

  // 2b. Execute autonomous self-calibration if triggered
  if (SystemLifecycle::is_no_radio_mode()) {
    FactoryCalibration::execute_self_calibration(this->hw_, OPENHVAC_PIN_STATUS_LED);
  }

  // 3. Power Rail Monitor & Level-Shifter Hardware
  this->power_monitor_.setup(this->hw_);

  // 4. Physical HVAC UART Bus & NVS Protocol Recipe
  this->bus_monitor_.setup(this->uart_, this);
#endif

  // 5. Observability: Climate State & Driver Logger Interceptors
  this->telemetry_.setup(this->climate_, *this);

  // 6. Announce Unified Diagnostic & Identity Banner
  BootBanner::dump(*this, nullptr);
}

void OpenHVACCore::notify_ac_bus_detected() {
  if (!g_boot_diag.ac_bus_detected) {
    g_boot_diag.ac_bus_detected = true;
    g_boot_diag.ac_response_ms = static_cast<uint16_t>(millis() - SystemLifecycle::get_boot_time());
    finalize_boot_diagnostics();
    BootBanner::dump_hvac_connected(*this, this->diag_server_.is_client_connected() ? &this->diag_server_ : nullptr);
  }
}

void OpenHVACCore::loop() {
  uint32_t now = millis();

#ifdef USE_ESP32
  // 1. Executive Lifecycle: Loop profiling, Wi-Fi RF dip, stability rollback commit
  SystemLifecycle::loop(now, *this);

  // 2. Physical HVAC Comm Bus: UART statistics & autonomous polarity self-healing
  this->bus_monitor_.loop(SystemLifecycle::get_boot_time());

  // 3. Out-of-band Diagnostic Server: Socket polling, client handshake, sniffer draining
  this->diag_server_.loop(*this, this->bus_monitor_, this->telemetry_);

  // 4. Observability: Periodic 10s health telemetry (emitted when verbose debug is active)
  this->telemetry_.loop(now, *this);
#endif
}

}  // namespace openhvac_core
}  // namespace esphome
