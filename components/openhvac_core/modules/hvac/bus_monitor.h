#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include "esphome/core/hal.h"
#include "../../openhvac_config.h"
#include "hvac_config.h"
#include "../events/openhvac_events.h"

#ifdef USE_ESP32
#include <driver/uart.h>
#endif

namespace esphome {

namespace openhvac_core {

class DiagServer;

enum class BusState : uint8_t {
  BOOT_GRACE = 0,
  SYNCED_ACTIVE,
  CABLE_DISCONNECTED,
  POLARITY_INVERTED,
  NOISY_OR_BAUD_FAULT,
  PARITY_ERROR,
  PROTOCOL_MISMATCH
};

const char *bus_state_to_string(BusState state);
const char *bus_state_to_key(BusState state);

struct BusFrame {
  uint32_t timestamp_ms{0};
  BusDirection dir{BusDirection::RX};
  uint8_t len{0};
  uint8_t data[32]{0};  // HVAC packets are typically 5-24 bytes
};

// Cohesive physical bus activity, sync, and timing telemetry
struct BusActivityStats {
  uint32_t last_activity_ms{0};
  uint32_t activity_count{0};
  uint32_t last_poll_ms{0};
  uint16_t response_latency_ms{0};
  bool hvac_online{false};
  uint8_t sync_byte{0};
};

// Hardware error counters
struct UartErrorCounters {
  uint32_t framing{0};
  uint32_t parity{0};
  uint32_t fifo_overflow{0};
  uint32_t break_detect{0};

  bool has_errors() const {
    return (framing | parity | fifo_overflow | break_detect) != 0;
  }
  void reset() { *this = {}; }
};

template <typename T, size_t N>
struct CircularHistory {
  T items[N]{};
  size_t head{0};
  size_t count{0};

  void push(const T &item) {
    this->items[this->head] = item;
    this->head = (this->head + 1) % N;
    if (this->count < N) this->count++;
  }

  size_t size() const { return this->count; }
  bool empty() const { return this->count == 0; }
  void clear() { this->head = this->count = 0; }

  const T &operator[](size_t i) const {
    size_t start = (this->head + N - this->count) % N;
    return this->items[(start + i) % N];
  }
};

template <typename T, size_t N>
struct FifoQueue {
  T items[N]{};
  size_t read_idx{0};
  size_t write_idx{0};
  size_t count{0};

  void push(const T &item) {
    if (this->count >= N) {
      this->read_idx = (this->read_idx + 1) % N;
      this->count--;
    }
    this->items[this->write_idx] = item;
    this->write_idx = (this->write_idx + 1) % N;
    this->count++;
  }

  bool pop(T &out) {
    if (this->count == 0) return false;
    out = this->items[this->read_idx];
    this->read_idx = (this->read_idx + 1) % N;
    this->count--;
    return true;
  }

  size_t size() const { return this->count; }
  bool empty() const { return this->count == 0; }
  void clear() { this->read_idx = this->write_idx = this->count = 0; }
};

class BusMonitor {
 public:
  BusMonitor() = default;

#ifdef USE_ESP32
  void init(uart_port_t port);
  uart_port_t get_uart_port() const { return this->uart_port_; }
#else
  int get_uart_port() const { return this->uart_port_; }
#endif
  void setup();
  void poll();
  // Cooperative main loop tick: collects hardware flags and evaluates bus health
  void loop(uint32_t boot_time_ms);

  // Event & Observation Subscriptions
  void set_frame_callback(BusFrameCallback cb) { this->frame_callback_ = std::move(cb); }
  void set_link_callback(BusLinkCallback cb) { this->link_callback_ = std::move(cb); }
  void set_hvac_online_callback(HvacOnlineCallback cb) { this->hvac_online_callback_ = std::move(cb); }

  BusLinkEvent get_link_event() const;

  // Dynamic Protocol Configuration
  const HvacProtocolConfig &get_config() const { return this->hvac_cfg_; }
  void set_baud(uint32_t baud);
  void set_polarity(bool inv_rx, bool inv_tx);
  void set_parity(uint8_t parity);
  bool reconfigure(const HvacProtocolConfig &cfg);
  bool reconfigure(const std::string &recipe, uint8_t recipe_ver,
                   uint32_t baud, uint8_t parity, uint8_t stop_bits, uint8_t inv_rx,
                   uint8_t inv_tx, uint16_t poll_ms = 1000);
  bool reconfigure(const std::string &driver, uint32_t baud,
                   uint8_t parity, uint8_t stop_bits, uint8_t inv_rx, uint8_t inv_tx,
                   uint16_t poll_ms, const std::string &slug, uint32_t cfg_crc = 0);
  void reset_config();

  // Activity & Health
  void mark_activity();
  void mark_rx_activity();
  void mark_tx_activity();
  bool is_bus_silent(uint32_t timeout_ms = timeouts::BUS_SILENT_THRESHOLD_MS) const;
  bool is_polarity_inverted() const { return this->hvac_cfg_.inv_rx != 0; }
  uint8_t get_consecutive_dropped_polls() const { return this->consecutive_dropped_polls_; }
  const char *get_disconnect_reason() const { return this->disconnect_reason_; }

  // Sniffer & Snoop API
  void snoop_tx(const uint8_t *data, size_t len);
  void snoop_rx(const uint8_t *data, size_t len);
  void record_frame(BusDirection dir, const uint8_t *data, size_t len);
  void drain_to(DiagServer &stream);
  void dump_history_to(DiagServer &stream);
  void clear_pending() { this->pending_.clear(); }

  // Hardware counters & Activity stats
  const UartErrorCounters &get_error_counters() const { return this->errors_; }
  const BusActivityStats &get_stats() const { return this->stats_; }
  uint32_t get_framing_errors() const { return this->errors_.framing; }
  uint32_t get_parity_errors() const { return this->errors_.parity; }
  uint32_t get_fifo_overflows() const { return this->errors_.fifo_overflow; }
  uint32_t get_break_detects() const { return this->errors_.break_detect; }
  uint32_t get_activity_count() const { return this->stats_.activity_count; }
  uint32_t get_last_bus_activity() const { return this->stats_.last_activity_ms; }
  bool is_hvac_online() const { return this->stats_.hvac_online; }
  uint16_t get_response_latency_ms() const { return this->stats_.response_latency_ms; }
  uint8_t get_sync_byte() const { return this->stats_.sync_byte; }
  void set_sync_byte(uint8_t byte) { this->stats_.sync_byte = byte; }

  BusState get_state() const { return this->state_; }
  const char *get_state_name() const { return bus_state_to_string(this->state_); }
  bool is_bus_fault() const {
    return this->state_ == BusState::POLARITY_INVERTED ||
           this->state_ == BusState::NOISY_OR_BAUD_FAULT ||
           this->state_ == BusState::PROTOCOL_MISMATCH ||
           this->state_ == BusState::CABLE_DISCONNECTED;
  }
  void set_protocol_mismatch(bool mismatch) { this->protocol_mismatch_ = mismatch; }
  bool is_protocol_mismatch() const { return this->protocol_mismatch_; }

 private:
  HvacProtocolConfig hvac_cfg_{};
  BusFrameCallback frame_callback_{nullptr};
  BusLinkCallback link_callback_{nullptr};
  HvacOnlineCallback hvac_online_callback_{nullptr};
  uint32_t init_time_ms_{0};

  void notify_link_state_change();

#ifdef USE_ESP32
  uart_port_t uart_port_{UART_NUM_1};
#else
  int uart_port_{1};
#endif

  BusActivityStats stats_{};
  UartErrorCounters errors_{};
  BusState state_{BusState::BOOT_GRACE};
  bool protocol_mismatch_{false};
  uint32_t fault_start_ms_{0};
  BusState pending_fault_state_{BusState::BOOT_GRACE};
  bool tx_in_flight_{false};
  uint32_t last_tx_ms_{0};
  uint8_t consecutive_dropped_polls_{0};
  const char *disconnect_reason_{"active"};

  // Fixed rolling buffer of sniffer frames (Flight Recorder)
  static constexpr size_t MAX_SNIFFER_FRAMES = 8;
  CircularHistory<BusFrame, MAX_SNIFFER_FRAMES> history_{};
  FifoQueue<BusFrame, MAX_SNIFFER_FRAMES> pending_{};
};

}  // namespace openhvac_core
}  // namespace esphome
