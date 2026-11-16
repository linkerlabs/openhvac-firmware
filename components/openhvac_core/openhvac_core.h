#pragma once

#include <string>
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/components/uart/uart_component.h"
#include "esphome/components/climate/climate.h"

#include "board_profile.h"
#include "modules/boot_diagnostics.h"
#include "modules/power_monitor.h"
#include "modules/bus_monitor.h"
#include "modules/diag_server.h"
#include "modules/telemetry_streamer.h"
#include "modules/factory_calibration.h"
#include "modules/system_lifecycle.h"
#include "modules/system_info.h"
#include "modules/ota_slot_manager.h"
#include "modules/diagnostic_telemetry.h"
#include "modules/provisioning_guard.h"
#include "modules/hvac_config.h"

#if __has_include("build_info.h")
#include "build_info.h"
#endif

#ifndef OPENHVAC_GIT_COMMIT
#define OPENHVAC_GIT_COMMIT "unknown"
#endif
#ifndef OPENHVAC_GIT_BRANCH
#define OPENHVAC_GIT_BRANCH "main"
#endif
#ifndef OPENHVAC_IS_DIRTY
#define OPENHVAC_IS_DIRTY 0
#endif

namespace esphome {
namespace openhvac_core {

class OpenHVACCore : public Component {
 public:
  OpenHVACCore() = default;

  float get_setup_priority() const override { return setup_priority::HARDWARE; }

  // Component lifecycle
  void setup() override;
  void loop() override;

  // External component references
  void set_uart(uart::UARTComponent *u) { this->uart_ = u; }
  void set_uart_port(int port);
  void set_climate(climate::Climate *c) { this->climate_ = c; }

  // Configuration setters (invoked by ESPHome codegen)
  void set_firmware_version(const std::string &v) { this->firmware_version_ = v; }
  void set_brand(const std::string &b) {
    this->brand_ = b;
    this->ota_manager_.set_brand(b);
  }
  void set_board_profile(const std::string &name, const std::string &rev);
  void set_hvac_library(const std::string &integration, const std::string &ver);
  void set_diagnostic_tags(const std::string &tags);
  void set_hardware_pins(const std::string &tx, const std::string &rx,
                         const std::string &led, const std::string &adc,
                         const std::string &diag_tx, const std::string &diag_rx);

  // Hardware identity & boot banner
  void init_hardware_identity();
  void dump_boot_banner(bool is_tcp = false);
  void mark_activity() { this->bus_monitor_.mark_activity(); }
  void mark_rx_activity() {
    this->notify_ac_bus_detected();
    this->bus_monitor_.mark_activity();
  }

  // Facade getters for YAML lambdas & diagnostics
  float get_supply_voltage() { return this->power_monitor_.sample_voltage(); }
  float get_last_voltage() const { return this->power_monitor_.get_last_voltage(); }
  const char *get_power_health_summary() const { return this->power_monitor_.get_health_summary(); }
  bool is_power_fault() const { return this->power_monitor_.is_fault(); }
  const char *get_power_target_name() const { return this->power_monitor_.get_target_name(); }
  float get_cal_divider() const { return this->power_monitor_.get_divider(); }

  uint32_t get_loop_time_ms() const { return this->last_loop_time_ms_; }
  uint32_t get_max_loop_time_ms() const { return this->max_loop_time_ms_; }
  void reset_max_loop_time() { this->max_loop_time_ms_ = 0; }

  uint32_t get_boot_count() const { return SystemLifecycle::get_boot_count(); }
  uint32_t get_brownout_count() const { return SystemLifecycle::get_brownout_count(); }
  uint32_t get_unstable_reboot_count() const { return SystemLifecycle::get_unstable_reboot_count(); }
  RadioMode get_radio_mode() const { return this->radio_mode_; }
  bool is_no_radio_mode() const { return this->radio_mode_ == RadioMode::NO_RADIO_CAL; }
  bool is_recovery_override() const { return this->radio_mode_ == RadioMode::RECOVERY_OVERRIDE; }
  const CalibrationResult &get_calibration_result() const { return this->cal_result_; }
  bool is_bus_silent() const { return this->bus_monitor_.is_bus_silent(); }
  bool is_polarity_inverted() const { return this->bus_monitor_.is_polarity_inverted(this->boot_time_); }
  uint32_t get_framing_errors() const { return this->bus_monitor_.get_framing_errors(); }
  uint32_t get_parity_errors() const { return this->bus_monitor_.get_parity_errors(); }
  uint32_t get_fifo_overflows() const { return this->bus_monitor_.get_fifo_overflows(); }

  const char *get_reset_reason() const { return SystemLifecycle::get_reset_reason(); }
  const char *get_git_commit() const { return OPENHVAC_GIT_COMMIT; }
  const char *get_git_branch() const { return OPENHVAC_GIT_BRANCH; }
  bool is_git_dirty() const { return OPENHVAC_IS_DIRTY != 0; }
  std::string get_build_summary() const {
    return std::string(OPENHVAC_GIT_BRANCH) + "@" + OPENHVAC_GIT_COMMIT + " (" + __DATE__ " " + __TIME__ + ")";
  }
  std::string get_board_rev() const;
  const char *get_board_version() const { return this->compiled_board_rev_.c_str(); }
  uint8_t get_board_rev_major() const { return this->board_rev_major_; }
  uint8_t get_board_rev_minor() const { return this->board_rev_minor_; }
  const char *get_board_name() const { return this->board_name_.c_str(); }
  const char *get_identity_source() const { return this->identity_source_.c_str(); }
  const char *get_mfg_batch() const { return this->mfg_batch_.c_str(); }
  const std::string &get_auth_sig() const { return this->auth_sig_; }
  bool is_hardware_signed() const { return !this->auth_sig_.empty(); }
  std::string get_auth_sig_short() const {
    if (this->auth_sig_.length() < 16) {
      return "[None / Unverified Hardware]";
    }
    return this->auth_sig_.substr(0, 8) + "... [Ed25519 Provisioned]";
  }
  bool is_profile_mismatch() const { return this->profile_mismatch_; }
  bool is_future_hardware() const { return BoardResolver::is_future_revision(); }
  const char *get_hw_sku() const { return this->hw_ ? this->hw_->hw_sku : "OH-ESP32-R10"; }
  const char *get_active_partition() const { return this->ota_manager_.get_running_partition_name(); }
  std::string get_elf_sha256() const { return system_info::get_elf_sha256(); }
  std::string get_short_sha() const { return system_info::get_short_sha(); }

  std::string get_hvac_lib_summary() const;
  std::string get_ip_address() const { return system_info::get_ip_address(); }
  std::string get_wifi_ssid() const { return system_info::get_wifi_ssid(); }
  int8_t get_wifi_rssi() const { return system_info::get_wifi_rssi(); }
  bool is_sniffer_active() const { return this->verbose_debug_ || this->diag_server_.is_client_connected(); }
  bool is_uart_snoop_active() const { return this->verbose_debug_; }
  void set_verbose_debug(bool enable);
  bool is_verbose_debug() const { return this->verbose_debug_; }

  void on_climate_state_change(climate::Climate &c) {
    this->telemetry_.format_climate_state(c, this->diag_server_, this->verbose_debug_);
  }
  void on_log_message(uint8_t level, const char *tag, const char *message, size_t message_len) {
    this->telemetry_.intercept_log_message(level, tag, message, message_len, this->diag_server_, this->verbose_debug_);
  }

  // Banner & inspect helpers
  const char *get_firmware_version() const { return this->firmware_version_.c_str(); }
  const char *get_brand() const { return this->brand_.c_str(); }
  const char *get_compiled_board_name() const { return this->compiled_board_name_.c_str(); }
  uint8_t get_compiled_rev_major() const { return this->compiled_rev_major_; }
  const BoardProfile *get_hardware_profile() const { return this->hw_; }
  int get_uart_port() const { return static_cast<int>(this->bus_monitor_.get_uart_port()); }
  const char *get_hvac_tx_pin() const { return this->hvac_tx_pin_str_; }
  const char *get_hvac_rx_pin() const { return this->hvac_rx_pin_str_; }
  const char *get_status_led_pin() const { return this->status_led_pin_str_; }
  int get_status_led_pin_int() const {
    if (this->status_led_pin_ >= 0) {
      return this->status_led_pin_;
    }
    return this->hw_ != nullptr ? this->hw_->status_led_pin : 2;
  }
  const char *get_rail_adc_pin() const { return this->rail_adc_pin_str_; }
  const char *get_diag_tx_pin() const { return this->diag_tx_pin_str_; }
  const char *get_diag_rx_pin() const { return this->diag_rx_pin_str_; }

  // Live Bus Sniffer API
  void snoop_tx(const uint8_t *data, size_t len);
  void snoop_rx(const uint8_t *data, size_t len);
  void notify_ac_bus_detected();

  // Dynamic Protocol Configuration API
  const HvacProtocolConfig &get_hvac_config() const { return this->hvac_cfg_; }
  void set_hvac_baud(uint32_t baud);
  void set_hvac_polarity(bool inv_rx, bool inv_tx);
  void set_hvac_parity(uint8_t parity);
  bool reconfigure_hvac(const std::string &recipe, uint8_t recipe_ver, uint32_t baud,
                        uint8_t parity, uint8_t stop_bits, uint8_t inv_rx, uint8_t inv_tx,
                        uint16_t poll_ms = 1000);
  bool reconfigure_hvac(const std::string &driver, uint32_t baud, uint8_t parity, uint8_t stop_bits,
                        uint8_t inv_rx, uint8_t inv_tx, uint16_t poll_ms,
                        const std::string &slug, uint32_t cfg_crc = 0);
  void reset_hvac_config();

  // On-Demand Telemetry Event Dispatcher (Home Assistant Native API)
  void send_telemetry_event();
  DiagnosticTelemetrySnapshot sample_diagnostic_telemetry();

  // Primary Subsystem Accessors (Mediator / Subsystem Accessor Pattern)
  PowerMonitor &power() { return this->power_monitor_; }
  const PowerMonitor &power() const { return this->power_monitor_; }
  BusMonitor &bus() { return this->bus_monitor_; }
  const BusMonitor &bus() const { return this->bus_monitor_; }
  DiagServer &diag() { return this->diag_server_; }
  const DiagServer &diag() const { return this->diag_server_; }
  DiagServer &diag_server() { return this->diag_server_; }
  const DiagServer &diag_server() const { return this->diag_server_; }
  TelemetryStreamer &telemetry() { return this->telemetry_; }
  const TelemetryStreamer &telemetry() const { return this->telemetry_; }
  OtaSlotManager &ota() { return this->ota_manager_; }
  const OtaSlotManager &ota() const { return this->ota_manager_; }
  SystemLifecycle lifecycle() const { return SystemLifecycle{}; }

  uint32_t get_boot_time() const { return this->boot_time_; }

  // Backward-compatible subsystem accessors
  BusMonitor &get_bus_monitor() { return this->bus_monitor_; }
  PowerMonitor &get_power_monitor() { return this->power_monitor_; }

 private:
  // Subsystems
  PowerMonitor power_monitor_;
  BusMonitor bus_monitor_;
  DiagServer diag_server_;
  TelemetryStreamer telemetry_;
  OtaSlotManager ota_manager_;

  // External component pointers
  uart::UARTComponent *uart_{nullptr};
  climate::Climate *climate_{nullptr};

  uint32_t boot_time_{0};

  // Compiled defaults
  std::string firmware_version_{"unknown"};
  std::string brand_{"unknown"};
  std::string compiled_board_name_{"openhvac"};
  std::string compiled_board_rev_{"1.0"};
  uint8_t compiled_rev_major_{1};
  uint8_t compiled_rev_minor_{0};

  // Active Hardware Identity attributes (loaded from factory partition)
  std::string board_name_{"openhvac"};
  uint8_t board_rev_major_{1};
  uint8_t board_rev_minor_{0};
  std::string identity_source_{"Compiled Default (Fallback)"};
  uint8_t schema_version_{1};
  std::string mfg_batch_{"unknown"};
  std::string auth_sig_{""};
  bool profile_mismatch_{false};

  // Hardware profile
  const BoardProfile *hw_{nullptr};

  // HVAC Library metadata
  std::string hvac_integration_{"generic"};
  std::string hvac_lib_version_{""};

  // Hardware Pins (Fixed inline storage to eliminate boot-time heap churn)
  int8_t hvac_tx_pin_{-1};
  int8_t hvac_rx_pin_{-1};
  int8_t status_led_pin_{-1};
  int8_t rail_adc_pin_{-1};
  int8_t diag_tx_pin_{-1};
  int8_t diag_rx_pin_{-1};

  char hvac_tx_pin_str_[12]{""};
  char hvac_rx_pin_str_[12]{""};
  char status_led_pin_str_[12]{""};
  char rail_adc_pin_str_[12]{""};
  char diag_tx_pin_str_[12]{""};
  char diag_rx_pin_str_[12]{""};

  bool verbose_debug_{false};
  uint32_t last_loop_iteration_ms_{0};
  uint32_t last_loop_time_ms_{0};
  uint32_t max_loop_time_ms_{0};

  RadioMode radio_mode_{RadioMode::NORMAL_WIFI};
  CalibrationResult cal_result_{};

  // Dynamic HVAC Protocol Configuration
  HvacProtocolConfig hvac_cfg_{};
};

}  // namespace openhvac_core
}  // namespace esphome
