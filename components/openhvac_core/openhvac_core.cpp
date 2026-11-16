#include "openhvac_core.h"
#include "openhvac_config.h"
#include <cstdio>
#include <array>
#include <cmath>
#include "esphome/core/log.h"
#include "esphome/components/wifi/wifi_component.h"
#include "esphome/components/network/util.h"
#include "esphome/components/climate/climate_mode.h"
#include "esphome/components/logger/logger.h"

#ifdef USE_ESP32
#include "esphome/components/uart/uart_component_esp_idf.h"
#include <esp_netif.h>
#include <esp_ota_ops.h>
#include <esp_app_desc.h>
#endif

#include "openhvac_hal.h"
#include "modules/boot_banner.h"
#include "factory_data.h"
#include "modules/hvac_config.h"
#include "modules/openhvac_descriptor.h"

#ifndef OPENHVAC_BRAND
#define OPENHVAC_BRAND "unknown"
#endif
#ifndef OPENHVAC_FIRMWARE_VERSION
#define OPENHVAC_FIRMWARE_VERSION "unknown"
#endif
#ifndef OPENHVAC_BOARD_NAME
#define OPENHVAC_BOARD_NAME "openhvac"
#endif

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
  this->compiled_board_name_ = name;
  this->compiled_board_rev_ = rev;
  this->board_name_ = name;

  int maj = 1, min = 0;
  const char *p = rev.c_str();
  while (*p && !isdigit((unsigned char)*p)) p++;
  if (*p && sscanf(p, "%d.%d", &maj, &min) >= 1) {
    this->compiled_rev_major_ = static_cast<uint8_t>(maj);
    this->compiled_rev_minor_ = static_cast<uint8_t>(min);
    this->board_rev_major_ = static_cast<uint8_t>(maj);
    this->board_rev_minor_ = static_cast<uint8_t>(min);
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
  snprintf(this->hvac_tx_pin_str_, sizeof(this->hvac_tx_pin_str_), "%s", tx.c_str());
  snprintf(this->hvac_rx_pin_str_, sizeof(this->hvac_rx_pin_str_), "%s", rx.c_str());
  snprintf(this->status_led_pin_str_, sizeof(this->status_led_pin_str_), "%s", led.c_str());
  snprintf(this->rail_adc_pin_str_, sizeof(this->rail_adc_pin_str_), "%s", adc.c_str());
  snprintf(this->diag_tx_pin_str_, sizeof(this->diag_tx_pin_str_), "%s", diag_tx.c_str());
  snprintf(this->diag_rx_pin_str_, sizeof(this->diag_rx_pin_str_), "%s", diag_rx.c_str());

  this->hvac_tx_pin_ = parse_pin_num(this->hvac_tx_pin_str_);
  this->hvac_rx_pin_ = parse_pin_num(this->hvac_rx_pin_str_);
  this->status_led_pin_ = parse_pin_num(this->status_led_pin_str_);
  this->rail_adc_pin_ = parse_pin_num(this->rail_adc_pin_str_);
  this->diag_tx_pin_ = parse_pin_num(this->diag_tx_pin_str_);
  this->diag_rx_pin_ = parse_pin_num(this->diag_rx_pin_str_);
}

std::string OpenHVACCore::get_hvac_lib_summary() const {
  if (this->hvac_lib_version_.empty() || this->hvac_lib_version_ == "native") {
    return this->hvac_integration_ + " (native)";
  }
  return this->hvac_integration_ + " @" + this->hvac_lib_version_;
}

std::string OpenHVACCore::get_hardware_summary() const {
  if (this->hw_ != nullptr) {
    if (BoardResolver::is_future_revision()) {
      return this->board_name_ + " Rev " + std::to_string(this->board_rev_major_) + "." +
             std::to_string(this->board_rev_minor_) + " [Compat: " + this->hw_->rev_name + " Profile] (" +
             this->identity_source_ + ")";
    }
    return std::string(this->board_name_) + " " + this->hw_->rev_name + " [" + this->hw_->hw_sku + "] (" + this->identity_source_ + ")";
  }
  return this->board_name_ + " Rev " + std::to_string(this->board_rev_major_) + "." + std::to_string(this->board_rev_minor_) + " (" + this->identity_source_ + ")";
}

std::string OpenHVACCore::get_board_rev() const {
  return std::to_string(this->board_rev_major_) + "." + std::to_string(this->board_rev_minor_);
}

const char *OpenHVACCore::get_active_partition() const {
#ifdef USE_ESP32
  const esp_partition_t *running = esp_ota_get_running_partition();
  return running != nullptr ? running->label : "ota_0";
#else
  return "ota_0";
#endif
}

int OpenHVACCore::get_uart_port() const {
#ifdef USE_ESP32
  return static_cast<int>(this->bus_monitor_.get_uart_port());
#else
  return 1;
#endif
}

void OpenHVACCore::init_hardware_identity() {
#ifdef USE_ESP32
  // 1. Resolve active hardware profile from immutable Rainbow Table & Silicon Resolver
  this->hw_ = &BoardResolver::get();
  this->identity_source_ = BoardResolver::get_source();

  // If silicon is completely unprovisioned, return immediately to let setup() stall safely
  if (BoardResolver::is_unprovisioned()) {
    return;
  }

  this->board_rev_major_ = this->hw_->rev_major;
  this->board_rev_minor_ = this->hw_->rev_minor;

  const auto &id = BoardResolver::get_identity();
  char bbuf[16];
  snprintf(bbuf, sizeof(bbuf), "20%02u-W%02u", id.mfg_year, id.mfg_week);
  this->mfg_batch_ = std::string(bbuf);
  this->schema_version_ = id.schema_ver;

  // 2. Read hardware metadata & auth signature via FactoryData abstraction
  uint32_t hw_flags = 0;
  FactoryData::read_calibration(
      this->board_name_,
      this->mfg_batch_,
      this->auth_sig_,
      hw_flags
  );

  // 3. Evaluate true universal hardware compatibility:
  // In a Universal Firmware architecture, the binary supports all board spins in the Rainbow Table.
  // A mismatch only occurs if the physical board revision is newer than the Rainbow Table (future hardware)
  // or outside safe compatibility boundaries.
  if (BoardResolver::is_future_revision()) {
    this->profile_mismatch_ = true;
    ESP_LOGW(TAG, "Hardware revision (%u.%u) is newer than firmware Rainbow Table. Update firmware!",
             this->board_rev_major_, this->board_rev_minor_);
  } else {
    this->profile_mismatch_ = false;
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

  // Record boot diagnostics hardware attributes
  g_boot_diag.pcb_major = this->board_rev_major_;
  g_boot_diag.pcb_minor = this->board_rev_minor_;
  g_boot_diag.hw_variant = BoardResolver::get_identity().hw_variant;
  g_boot_diag.identity_crc = BoardResolver::get_identity().crc16;
  if (BoardResolver::is_auto_healed()) {
    g_boot_diag.hal_state = HalSyncState::HEALED_NVS_FROM_EFUSE;
  } else if (BoardResolver::is_bench_mode()) {
    g_boot_diag.hal_state = HalSyncState::FALLBACK_NVS_ONLY;
  } else {
    g_boot_diag.hal_state = HalSyncState::SYNCED_EFUSE_AND_NVS;
  }

  // 4. Physical HVAC UART Bus & NVS Protocol Recipe
  this->bus_monitor_.setup(this->uart_, this->hvac_cfg_);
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
  this->bus_monitor_.loop(this->boot_time_, &this->hvac_cfg_);

  // 3. Out-of-band Diagnostic Server: Socket polling, client handshake, sniffer draining
  this->diag_server_.loop(*this, this->bus_monitor_, this->telemetry_);

  // 4. Observability: Periodic 10s health telemetry (emitted when verbose debug is active)
  this->telemetry_.loop(now, *this, &this->diag_server_, this->verbose_debug_);
#endif
}

void OpenHVACCore::set_verbose_debug(bool enable) {
  if (this->verbose_debug_ == enable) {
    return;
  }
  this->verbose_debug_ = enable;

  char buf[128];
  snprintf(buf, sizeof(buf),
           "\r\n[OPENHVAC:DEBUG] state=%s logger=%s telemetry=%s\r\n",
           enable ? "ON" : "OFF",
           enable ? "DEBUG" : "INFO",
           enable ? "10s" : "DISABLED");

  fputs(buf, stdout);
  fflush(stdout);
  if (this->diag_server_.is_client_connected()) {
    this->diag_server_.send(buf);
  }
}

void OpenHVACCore::snoop_tx(const uint8_t *data, size_t len) {
  this->bus_monitor_.record_frame(BusDirection::TX, data, len);
  if (this->verbose_debug_) {
    this->telemetry_.log_uart_frame("TX ->", data, len);
  }
}

void OpenHVACCore::snoop_rx(const uint8_t *data, size_t len) {
  this->notify_ac_bus_detected();
  this->bus_monitor_.record_frame(BusDirection::RX, data, len);
  if (this->verbose_debug_) {
    this->telemetry_.log_uart_frame("RX <-", data, len);
  }
}

void OpenHVACCore::on_climate_state_change(climate::Climate &c) {
  this->telemetry_.format_climate_state(c, this->diag_server_, this->verbose_debug_);
}

void OpenHVACCore::on_log_message(uint8_t level, const char *tag, const char *message, size_t message_len) {
  this->telemetry_.intercept_log_message(level, tag, message, message_len, this->diag_server_, this->verbose_debug_);
}

DiagnosticTelemetrySnapshot OpenHVACCore::sample_diagnostic_telemetry() {
  return DiagnosticTelemetrySnapshot::capture(*this);
}

void OpenHVACCore::send_telemetry_event() {
  this->telemetry_.send_telemetry_event(*this);
}

void OpenHVACCore::set_hvac_baud(uint32_t baud) {
  this->bus_monitor_.set_baud(this->hvac_cfg_, baud);
}

void OpenHVACCore::set_hvac_polarity(bool inv_rx, bool inv_tx) {
  this->bus_monitor_.set_polarity(this->hvac_cfg_, inv_rx, inv_tx);
}

void OpenHVACCore::set_hvac_parity(uint8_t parity) {
  this->bus_monitor_.set_parity(this->hvac_cfg_, parity);
}

bool OpenHVACCore::reconfigure_hvac(const std::string &recipe, uint8_t recipe_ver, uint32_t baud,
                                    uint8_t parity, uint8_t stop_bits, uint8_t inv_rx, uint8_t inv_tx,
                                    uint16_t poll_ms) {
  return this->bus_monitor_.reconfigure(this->hvac_cfg_, recipe, recipe_ver, baud, parity, stop_bits, inv_rx, inv_tx, poll_ms);
}

bool OpenHVACCore::reconfigure_hvac(const std::string &driver, uint32_t baud, uint8_t parity, uint8_t stop_bits,
                                    uint8_t inv_rx, uint8_t inv_tx, uint16_t poll_ms,
                                    const std::string &slug, uint32_t cfg_crc) {
  return this->bus_monitor_.reconfigure(this->hvac_cfg_, driver, baud, parity, stop_bits, inv_rx, inv_tx, poll_ms, slug, cfg_crc);
}

void OpenHVACCore::reset_hvac_config() {
  this->bus_monitor_.reset_config(this->hvac_cfg_);
}

}  // namespace openhvac_core
}  // namespace esphome
