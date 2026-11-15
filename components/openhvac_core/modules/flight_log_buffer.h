#pragma once

#include <cstdint>
#include <cstddef>
#include "../openhvac_config.h"

namespace esphome {
namespace openhvac_core {

class DiagServer;

class FlightLogBuffer {
 public:
  FlightLogBuffer() = default;

  void record(uint32_t timestamp_ms, const char *tag, const char *message, size_t message_len);
  void dump_to(DiagServer &stream);
  void clear();

  size_t get_boot_bytes_used() const { return this->boot_len_; }
  size_t get_rolling_bytes_used() const { return this->rolling_count_; }
  bool is_boot_frozen() const { return this->boot_frozen_; }

 private:
#if OPENHVAC_ENABLE_FLIGHT_LOG
  void append_boot_record(const char *record, size_t len);
  void append_rolling_record(const char *record, size_t len);

  // Zone 1: Frozen Boot Capture (Captured during cold boot window)
  char boot_buffer_[flight_log::BOOT_LOG_BUFFER_SIZE]{0};
  size_t boot_len_{0};
  bool boot_frozen_{false};

  // Zone 2: Circular Rolling FIFO (Recent operations after boot)
  char rolling_buffer_[flight_log::ROLLING_LOG_BUFFER_SIZE]{0};
  size_t rolling_head_{0};   // Next write index
  size_t rolling_tail_{0};   // Oldest valid index
  size_t rolling_count_{0};  // Bytes currently stored
  bool rolling_wrapped_{false}; // True once rolling buffer has wrapped around
#endif
};

}  // namespace openhvac_core
}  // namespace esphome
