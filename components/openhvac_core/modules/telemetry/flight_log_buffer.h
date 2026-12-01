#pragma once

#include <cstdint>
#include <cstddef>
#include "../../openhvac_config.h"

namespace esphome {
namespace openhvac_core {

class DiagServer;

// True when an ESPHome log message already carries its own "[L][tag:line]:" header
// (optionally behind an ANSI colour prefix such as "\033[0;32m"), so callers must not add a tag again.
inline bool is_preformatted_log_line(const char *message, size_t len) {
  size_t i = 0;
  if (len > 1 && message[0] == '\033' && message[1] == '[') {
    i = 2;
    while (i < len && message[i] != 'm') {
      i++;
    }
    i++;  // skip the 'm'
  }
  return i < len && message[i] == '[';
}

#if OPENHVAC_ENABLE_FLIGHT_LOG

// Zone 1: Frozen Boot Capture. Filled after boot until the memory limit (BOOT_LOG_BUFFER_SIZE) or the time limit
// (BOOT_FREEZE_TIME_MS) is reached, whichever comes first, then frozen and read-only (see openhvac_config.h, flight_log::).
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

// The last frame seen in one direction, to collapse an identical repeat (the AC answers the same status frame every poll).
// Compared byte by byte, never by hash: a collision must not hide a changed frame.
struct FrameMemo {
  static constexpr size_t MAX_BYTES = 256;  // same clamp as the live path (DiagOrchestrator::MAX_FRAME_PAYLOAD)
  uint8_t bytes[MAX_BYTES]{};
  size_t shown{0};       // bytes kept (min(total, MAX_BYTES))
  size_t total{0};       // the real frame length (a 300-byte frame is not a repeat of its own first 256 bytes)
  uint16_t count{0};     // consecutive occurrences, the first one included; 0 = nothing remembered
  bool matches(const uint8_t *data, size_t shown_len, size_t total_len) const;
  void remember(const uint8_t *data, size_t shown_len, size_t total_len);
};

#endif

class FlightLogBuffer {
 public:
  FlightLogBuffer() = default;

  void record(uint32_t timestamp_ms, const char *tag, const char *message, size_t message_len);
  // Boot capture only (the live log and the TCP stream keep the plain spaced hex): frames are stored in the compact form of
  // frame_hex.h, and a frame identical to the previous one in the same direction is stored as `=prev xN`.
  void record_frame(uint32_t timestamp_ms, const char *direction, const uint8_t *data, size_t len);
  void dump_to(DiagServer &stream);
  void clear();

#if OPENHVAC_ENABLE_FLIGHT_LOG
  size_t get_boot_bytes_used() const { return this->boot_zone_.len; }
  const char *get_boot_buffer() const { return this->boot_zone_.buffer; }
  bool is_boot_frozen() const { return this->boot_zone_.frozen; }
#else
  size_t get_boot_bytes_used() const { return 0; }
  const char *get_boot_buffer() const { return nullptr; }
  bool is_boot_frozen() const { return true; }
#endif

 private:
#if OPENHVAC_ENABLE_FLIGHT_LOG
  BootLogZone boot_zone_{};
  FrameMemo frame_memo_[2]{};  // [0] TX, [1] RX (about 530 B of RAM, only in builds with the boot capture)
#endif
};

}  // namespace openhvac_core
}  // namespace esphome
