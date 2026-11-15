#pragma once

#include <cstdint>
#include <cstddef>
#include "esphome/core/hal.h"
#include "../openhvac_config.h"

#ifdef USE_ESP32
#include <driver/uart.h>
#endif

namespace esphome {
namespace openhvac_core {

class DiagStream;
struct HvacProtocolConfig;

enum class BusDirection : uint8_t {
  TX = 0,
  RX = 1
};

struct BusFrame {
  uint32_t timestamp_ms{0};
  BusDirection dir{BusDirection::RX};
  uint8_t len{0};
  uint8_t data[32]{0};  // HVAC packets are typically 5-24 bytes
};

class BusMonitor {
 public:
  BusMonitor() = default;

#ifdef USE_ESP32
  void init(uart_port_t port);
  uart_port_t get_uart_port() const { return this->uart_port_; }
#endif
  void poll();
  // Cooperative main loop tick: collects hardware flags and evaluates auto-inversion
  void loop(uint32_t boot_time_ms, HvacProtocolConfig *cfg = nullptr);
  bool is_auto_invert_tested() const { return this->auto_invert_tested_; }
  void reset_auto_invert() { this->auto_invert_tested_ = false; }

  // Activity & Health
  void mark_activity();
  bool is_bus_silent(uint32_t timeout_ms = timeouts::BUS_SILENT_THRESHOLD_MS) const;
  bool is_polarity_inverted(uint32_t boot_time_ms, uint32_t grace_period_ms = timeouts::POLARITY_GRACE_PERIOD_MS) const;

  // Sniffer API
  void record_frame(BusDirection dir, const uint8_t *data, size_t len);
  void drain_to(DiagStream &stream);
  void dump_history_to(DiagStream &stream);

  // Hardware counters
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
  bool auto_invert_tested_{false};

  // Fixed rolling buffer of sniffer frames (Flight Recorder)
  static constexpr size_t MAX_SNIFFER_FRAMES = 8;
  BusFrame history_[MAX_SNIFFER_FRAMES]{};
  size_t history_head_{0};
  size_t history_count_{0};

  // Queue of unstreamed frames waiting for active TCP client
  BusFrame pending_[MAX_SNIFFER_FRAMES]{};
  size_t pending_read_{0};
  size_t pending_write_{0};
  size_t pending_count_{0};
};

}  // namespace openhvac_core
}  // namespace esphome
