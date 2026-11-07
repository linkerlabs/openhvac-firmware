#pragma once

#include <cstdint>
#include "esphome/core/hal.h"

#ifdef USE_ESP32
#include <driver/uart.h>
#endif

namespace esphome {
namespace openhvac_core {

class BusMonitor {
 public:
  BusMonitor() = default;

#ifdef USE_ESP32
  void init(uart_port_t port);
  uart_port_t get_uart_port() const { return this->uart_port_; }
#endif
  void poll();

  void mark_activity();
  bool is_bus_silent(uint32_t timeout_ms = 20000) const;
  bool is_polarity_inverted(uint32_t boot_time_ms) const;

  uint32_t get_framing_errors() const { return this->framing_errors_; }
  uint32_t get_parity_errors() const { return this->parity_errors_; }
  uint32_t get_fifo_overflows() const { return this->fifo_overflows_; }
  uint32_t get_break_detects() const { return this->break_detects_; }
  uint32_t get_activity_count() const { return this->activity_count_; }
  uint32_t get_last_bus_activity() const { return this->last_bus_activity_; }

 private:
#ifdef USE_ESP32
  uart_port_t uart_port_{UART_NUM_1};
#endif
  uint32_t last_bus_activity_{0};
  uint32_t activity_count_{0};
  uint32_t last_poll_ms_{0};

  uint32_t framing_errors_{0};
  uint32_t parity_errors_{0};
  uint32_t fifo_overflows_{0};
  uint32_t break_detects_{0};
};

}  // namespace openhvac_core
}  // namespace esphome
