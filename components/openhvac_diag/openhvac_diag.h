#pragma once

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/components/uart/uart_component.h"
#ifdef USE_ESP32
#include "esphome/components/uart/uart_component_esp_idf.h"
#include <esp_system.h>
#include <driver/uart.h>
#include <soc/uart_struct.h>
#include <hal/uart_ll.h>
#endif
#include "esphome/components/climate/climate.h"

namespace esphome {
namespace openhvac_diag {

#ifdef USE_ESP32
// Survives software reboots, task watchdogs, and brief supply dips without flash wear
RTC_NOINIT_ATTR static struct {
  uint32_t magic;
  uint32_t brownout_count;
  uint32_t boot_count;
} rtc_store;

#define OPENHVAC_RTC_MAGIC 0x48564143 // "HVAC" in ASCII
#endif

class OpenHVACDiag : public Component {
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
  std::string reset_reason_str_{"Unknown"};

  // Error tracking counters
  uint32_t framing_errors_{0};
  uint32_t parity_errors_{0};
  uint32_t fifo_overflows_{0};
  uint32_t break_detects_{0};

  OpenHVACDiag() = default;

  void set_uart(uart::UARTComponent *u) { this->uart_ = u; }
  void set_climate(climate::Climate *c) { this->climate_ = c; }

  void setup() override;
  void loop() override;

  void mark_activity();

  const char *get_reset_reason() const { return this->reset_reason_str_.c_str(); }
  uint32_t get_boot_count() const;
  uint32_t get_brownout_count() const;
  bool is_bus_silent() const { return (millis() - this->last_bus_activity_ > 20000); }
  bool is_polarity_inverted() const;
  uint32_t get_framing_errors() const { return this->framing_errors_; }
  uint32_t get_parity_errors() const { return this->parity_errors_; }
  uint32_t get_fifo_overflows() const { return this->fifo_overflows_; }
};

}  // namespace openhvac_diag
}  // namespace esphome
