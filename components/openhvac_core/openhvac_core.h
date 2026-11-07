#pragma once

#include <string>
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/components/uart/uart_component.h"
#ifdef USE_ESP32
#include "esphome/components/uart/uart_component_esp_idf.h"
#include <esp_attr.h>
#include <esp_system.h>
#include <driver/uart.h>
#include <soc/uart_struct.h>
#include <hal/uart_ll.h>
#include <nvs_flash.h>
#include <nvs.h>
#endif
#include "esphome/components/climate/climate.h"
#include "board_profile.h"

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

using namespace std;

#ifdef USE_ESP32
// Survives software reboots, task watchdogs, and brief supply dips without flash wear
RTC_NOINIT_ATTR static struct {
  uint32_t magic;
  uint32_t brownout_count;
  uint32_t boot_count;
} rtc_store;

#define OPENHVAC_RTC_MAGIC 0x48564143 // "HVAC" in ASCII
#endif

class OpenHVACCore : public Component {
 public:
  uart::UARTComponent *uart_{nullptr};
  climate::Climate *climate_{nullptr};

#ifdef USE_ESP32
  uart_port_t uart_port_{UART_NUM_1};
#endif

  uint32_t boot_time_{0};
  uint32_t last_bus_activity_{0};
  uint32_t activity_count_{0};
  uint32_t last_poll_ms_{0};
  string reset_reason_str_{"Unknown"};

  // Metadata attributes (Compiled defaults)
  string firmware_version_{"unknown"};
  string brand_{"unknown"};
  string compiled_board_name_{"openhvac"};
  string compiled_board_rev_{"1.0"};
  uint8_t compiled_rev_major_{1};
  uint8_t compiled_rev_minor_{0};

  // Active Hardware Identity attributes (loaded from isolated factory partition)
  string board_name_{"openhvac"};
  uint8_t board_rev_major_{1};
  uint8_t board_rev_minor_{0};
  string identity_source_{"Compiled Default (Fallback)"};
  uint16_t cal_vref_mv_{1100};
  float cal_divider_{2.0f};
  uint8_t schema_version_{1};
  string mfg_batch_{"unknown"};
  bool profile_mismatch_{false};

  // Active Hardware Rainbow Contract
  const BoardProfile *hw_{nullptr};
  float last_voltage_{0.0f};

  // HVAC Integration Library metadata
  string hvac_integration_{"generic"};
  string hvac_lib_version_{""};

  // Hardware Pins
  string hvac_tx_pin_{""};
  string hvac_rx_pin_{""};
  string status_led_pin_{""};
  string rail_adc_pin_{""};
  string diag_tx_pin_{""};
  string diag_rx_pin_{""};

  // Error tracking counters
  uint32_t framing_errors_{0};
  uint32_t parity_errors_{0};
  uint32_t fifo_overflows_{0};
  uint32_t break_detects_{0};

  OpenHVACCore() = default;

  float get_setup_priority() const override { return setup_priority::HARDWARE; }

  void set_uart(uart::UARTComponent *u) { this->uart_ = u; }
  void set_uart_port(int port) {
#ifdef USE_ESP32
    this->uart_port_ = static_cast<uart_port_t>(port);
#endif
  }
  void set_climate(climate::Climate *c) { this->climate_ = c; }

  void set_firmware_version(const string &v) { this->firmware_version_ = v; }
  void set_brand(const string &b) { this->brand_ = b; }
  void set_board_profile(const string &name, const string &rev) {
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

  void set_hvac_library(const string &integration, const string &ver) {
    this->hvac_integration_ = integration;
    this->hvac_lib_version_ = ver;
  }
  void set_hardware_pins(const string &tx, const string &rx,
                         const string &led, const string &adc,
                         const string &diag_tx, const string &diag_rx) {
    this->hvac_tx_pin_ = tx;
    this->hvac_rx_pin_ = rx;
    this->status_led_pin_ = led;
    this->rail_adc_pin_ = adc;
    this->diag_tx_pin_ = diag_tx;
    this->diag_rx_pin_ = diag_rx;
  }

  string get_hvac_lib_summary() const {
    if (this->hvac_lib_version_.empty() || this->hvac_lib_version_ == "native") {
      return this->hvac_integration_ + " (native)";
    }
    return this->hvac_integration_ + " @" + this->hvac_lib_version_;
  }

  string get_hardware_summary() const {
    if (this->hw_ != nullptr) {
      return string(this->board_name_) + " " + this->hw_->rev_name + " [" + this->hw_->hw_sku + "] (" + this->identity_source_ + ")";
    }
    return this->board_name_ + " Rev " + to_string(this->board_rev_major_) + "." + to_string(this->board_rev_minor_) + " (" + this->identity_source_ + ")";
  }

  void init_hardware_identity();
  void dump_boot_banner();

  void setup() override;
  void loop() override;

  void mark_activity();

  const char *get_reset_reason() const { return this->reset_reason_str_.c_str(); }
  const char *get_git_commit() const { return OPENHVAC_GIT_COMMIT; }
  const char *get_git_branch() const { return OPENHVAC_GIT_BRANCH; }
  bool is_git_dirty() const { return OPENHVAC_IS_DIRTY != 0; }
  string get_build_summary() const {
    return string(OPENHVAC_GIT_BRANCH) + "@" + OPENHVAC_GIT_COMMIT + " (" + __DATE__ " " + __TIME__ + ")";
  }
  string get_board_rev() const {
    return to_string(this->board_rev_major_) + "." + to_string(this->board_rev_minor_);
  }
  const char *get_board_version() const { return this->compiled_board_rev_.c_str(); }
  uint8_t get_board_rev_major() const { return this->board_rev_major_; }
  uint8_t get_board_rev_minor() const { return this->board_rev_minor_; }
  const char *get_board_name() const { return this->board_name_.c_str(); }
  const char *get_identity_source() const { return this->identity_source_.c_str(); }
  const char *get_mfg_batch() const { return this->mfg_batch_.c_str(); }
  uint16_t get_cal_vref() const { return this->cal_vref_mv_; }
  float get_cal_divider() const { return this->hw_ ? this->hw_->divider_ratio : this->cal_divider_; }
  bool is_profile_mismatch() const { return this->profile_mismatch_; }

  // Power sensing & dynamic health diagnostics
  float get_supply_voltage();
  const char *get_power_health_summary() const;
  bool is_power_fault() const;
  const char *get_power_target_name() const { return this->hw_ ? this->hw_->power_target_name : "Internal 3.3V Rail"; }
  const char *get_hw_sku() const { return this->hw_ ? this->hw_->hw_sku : "OH-ESP32-R10"; }
  float get_last_voltage() const { return this->last_voltage_; }

  uint32_t get_boot_count() const;
  uint32_t get_brownout_count() const;
  bool is_bus_silent() const { return (millis() - this->last_bus_activity_ > 20000); }
  bool is_polarity_inverted() const;
  uint32_t get_framing_errors() const { return this->framing_errors_; }
  uint32_t get_parity_errors() const { return this->parity_errors_; }
  uint32_t get_fifo_overflows() const { return this->fifo_overflows_; }
};

}  // namespace openhvac_core
}  // namespace esphome
