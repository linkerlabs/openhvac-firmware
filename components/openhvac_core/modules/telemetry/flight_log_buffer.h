#pragma once

#include <cstdint>
#include <cstddef>
#include "../../openhvac_config.h"

namespace esphome {
namespace openhvac_core {

class DiagServer;

#if OPENHVAC_ENABLE_FLIGHT_LOG

// Zone 1: Frozen Boot Capture (Captured during cold boot window)
struct BootLogZone {
  char buffer[flight_log::BOOT_LOG_BUFFER_SIZE]{0};
  size_t len{0};
  bool frozen{false};

  void append(const char *record, size_t rlen);
  void dump_to(DiagServer &stream) const;
  void clear() {
    len = 0;
    frozen = false;
  }
};

// Zone 2: Circular Rolling FIFO (Recent operations after boot)
struct RollingLogZone {
  char buffer[flight_log::ROLLING_LOG_BUFFER_SIZE]{0};
  size_t head{0};              // Next write index
  size_t tail{0};              // Oldest valid index
  size_t count{0};             // Bytes currently stored
  bool wrapped{false};         // True once rolling buffer has wrapped around

  void append(const char *record, size_t rlen);
  void dump_to(DiagServer &stream, size_t boot_len) const;
  void clear() {
    head = tail = count = 0;
    wrapped = false;
  }
};

#endif

class FlightLogBuffer {
 public:
  FlightLogBuffer() = default;

  void record(uint32_t timestamp_ms, const char *tag, const char *message, size_t message_len);
  void dump_to(DiagServer &stream);
  void clear();

#if OPENHVAC_ENABLE_FLIGHT_LOG
  size_t get_boot_bytes_used() const { return this->boot_zone_.len; }
  size_t get_rolling_bytes_used() const { return this->rolling_zone_.count; }
  bool is_boot_frozen() const { return this->boot_zone_.frozen; }
#else
  size_t get_boot_bytes_used() const { return 0; }
  size_t get_rolling_bytes_used() const { return 0; }
  bool is_boot_frozen() const { return true; }
#endif

 private:
#if OPENHVAC_ENABLE_FLIGHT_LOG
  BootLogZone boot_zone_{};
  RollingLogZone rolling_zone_{};
#endif
};

}  // namespace openhvac_core
}  // namespace esphome
