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

static inline int8_t parse_pin_num(const char *str) {
  if (str == nullptr || *str == '\0') return -1;
  while (*str && !isdigit(static_cast<unsigned char>(*str)) && *str != '-') str++;
  if (*str) return static_cast<int8_t>(atoi(str));
  return -1;
}

void OpenHVACCore::set_hardware_pins(const std::string &tx, const std::string &rx,
                                     const std::string &led, const std::string &adc,
                                     const std::string &diag_tx, const std::string &diag_rx) {
  snprintf(this->pins_.hvac_tx_str, sizeof(this->pins_.hvac_tx_str), "%s", tx.c_str());
  snprintf(this->pins_.hvac_rx_str, sizeof(this->pins_.hvac_rx_str), "%s", rx.c_str());
  snprintf(this->pins_.status_led_str, sizeof(this->pins_.status_led_str), "%s", led.c_str());
  snprintf(this->pins_.rail_adc_str, sizeof(this->pins_.rail_adc_str), "%s", adc.c_str());
  snprintf(this->pins_.diag_tx_str, sizeof(this->pins_.diag_tx_str), "%s", diag_tx.c_str());
  snprintf(this->pins_.diag_rx_str, sizeof(this->pins_.diag_rx_str), "%s", diag_rx.c_str());

  this->pins_.hvac_tx = parse_pin_num(this->pins_.hvac_tx_str);
  this->pins_.hvac_rx = parse_pin_num(this->pins_.hvac_rx_str);
  this->pins_.status_led = parse_pin_num(this->pins_.status_led_str);
  this->pins_.rail_adc = parse_pin_num(this->pins_.rail_adc_str);
  this->pins_.diag_tx = parse_pin_num(this->pins_.diag_tx_str);
  this->pins_.diag_rx = parse_pin_num(this->pins_.diag_rx_str);
}

int OpenHVACCore::get_status_led_pin_int() const {
  if (this->pins_.status_led >= 0) {
    return this->pins_.status_led;
  }
  return this->hw_ != nullptr ? this->hw_->status_led_pin : 2;
}

std::string OpenHVACCore::get_hvac_lib_summary() const {
  if (this->hvac_lib_version_.empty() || this->hvac_lib_version_ == "native") {
    return this->hvac_integration_ + " (native)";
  }
  return this->hvac_integration_ + " @" + this->hvac_lib_version_;
}

void OpenHVACCore::init_hardware_identity() {
#ifdef USE_ESP32
  // 1. Resolve active hardware profile from immutable Rainbow Table & Silicon Resolver
  this->hw_ = &BoardResolver::get();
  this->identity_.source = BoardResolver::get_source();

  // If silicon is completely unprovisioned, return immediately to let setup() stall safely
  if (BoardResolver::is_unprovisioned()) {
    return;
  }

  this->identity_.rev_major = this->hw_->rev_major;
  this->identity_.rev_minor = this->hw_->rev_minor;

  const auto &id = BoardResolver::get_identity();
  char bbuf[16];
  snprintf(bbuf, sizeof(bbuf), "20%02u-W%02u", id.mfg_year, id.mfg_week);
  this->identity_.mfg_batch = std::string(bbuf);
  this->identity_.schema_version = id.schema_ver;

  // 2. Read hardware metadata & auth signature via FactoryData abstraction
  uint32_t hw_flags = 0;
  FactoryData::read_calibration(
      this->identity_.board_name,
      this->identity_.mfg_batch,
      this->identity_.auth_sig,
      hw_flags
  );

  // 3. Evaluate true universal hardware compatibility
  if (BoardResolver::is_future_revision()) {
    this->identity_.profile_mismatch = true;
    ESP_LOGW(TAG, "Hardware revision (%u.%u) is newer than firmware Rainbow Table. Update firmware!",
             this->identity_.rev_major, this->identity_.rev_minor);
  } else {
    this->identity_.profile_mismatch = false;
  }

  // 4. Record hardware identity attributes into boot diagnostics
  g_boot_diag.pcb_major = this->identity_.rev_major;
  g_boot_diag.pcb_minor = this->identity_.rev_minor;
  g_boot_diag.hw_variant = id.hw_variant;
  g_boot_diag.identity_crc = id.crc16;
  if (BoardResolver::is_auto_healed()) {
    g_boot_diag.hal_state = HalSyncState::HEALED_NVS_FROM_EFUSE;
  } else if (BoardResolver::is_bench_mode()) {
    g_boot_diag.hal_state = HalSyncState::FALLBACK_NVS_ONLY;
  } else {
    g_boot_diag.hal_state = HalSyncState::SYNCED_EFUSE_AND_NVS;
  }
#endif
}

void OpenHVACCore::setup() {
  this->boot_time_ = millis();

#ifdef USE_ESP32
  // 1. Silicon Lifecycle & Failsafe Boot Window (RTC reset reason & BOOT-pin hold)
  this->radio_mode_ = SystemLifecycle::setup(this->get_status_led_pin_int(), this->radio_mode_);

  // 2. Hardware Identity & Silicon Provisioning Verification
  this->init_hardware_identity();
  if (this->hw_ == nullptr) {
    this->hw_ = &BoardResolver::get();
  }

  // 2a. Stall gate for unprovisioned silicon (halts immediately to protect physical hardware)
  ProvisioningGuard::halt_if_unprovisioned(this->get_status_led_pin_int());

  // 2b. Execute autonomous self-calibration if triggered
  if (this->radio_mode_ == RadioMode::NO_RADIO_CAL) {
    this->cal_result_ = FactoryCalibration::execute_self_calibration(this->hw_, this->get_status_led_pin_int());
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
