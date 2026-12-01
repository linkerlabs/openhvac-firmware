#include "flight_log_buffer.h"
#include "diag_server.h"
#include "frame_hex.h"
#include "../utils/utf8_safe.h"
#include <cstdio>
#include <cstring>
#include <algorithm>

namespace esphome {
namespace openhvac_core {

#if OPENHVAC_ENABLE_FLIGHT_LOG

void BootLogZone::append(const char *record, size_t len) {
  if (this->frozen || record == nullptr || len == 0) {
    return;
  }
  static constexpr const char SEAL_MSG[] = "\r\n[BOOT LOG SEALED: CAPACITY REACHED]\r\n";
  static constexpr size_t SEAL_LEN = sizeof(SEAL_MSG) - 1;

  // As long as there is room for the record plus the seal banner, append normally
  if (this->len + len + SEAL_LEN <= flight_log::BOOT_LOG_BUFFER_SIZE) {
    std::memcpy(&this->buffer[this->len], record, len);
    this->len += len;
  } else {
    // Capacity threshold reached: append seal message and permanently freeze
    size_t remaining = flight_log::BOOT_LOG_BUFFER_SIZE - this->len;
    size_t to_copy = std::min(SEAL_LEN, remaining);
    if (to_copy > 0) {
      std::memcpy(&this->buffer[this->len], SEAL_MSG, to_copy);
      this->len += to_copy;
    }
    this->frozen = true;
  }
}

void BootLogZone::dump_to(DiagServer &stream) const {
  if (this->len > 0) {
    stream.send("=================================================================\r\n");
    char hdr[128];
    snprintf(hdr, sizeof(hdr), "--- BOOT HVAC LOG CAPTURE (%zu bytes / first %us) ---\r\n",
             this->len,
             static_cast<unsigned int>(flight_log::BOOT_FREEZE_TIME_MS / 1000));
    stream.send(hdr);
    stream.send("=================================================================\r\n");
    stream.send(reinterpret_cast<const uint8_t *>(this->buffer), this->len);
    stream.send("-----------------------------------------------------------------\r\n\r\n");
  }
}

void FlightLogBuffer::record(uint32_t timestamp_ms, const char *tag, const char *message, size_t message_len) {
  if (tag == nullptr || message == nullptr || message_len == 0) {
    return;
  }

  // Time limit of the boot capture: freeze once BOOT_FREEZE_TIME_MS after boot has passed. (The other limit, memory, freezes the
  // zone inside BootLogZone::append.) Whichever comes first wins; both are permanent.
  if (timestamp_ms >= flight_log::BOOT_FREEZE_TIME_MS) {
    this->boot_zone_.frozen = true;
    return;
  }
  if (this->boot_zone_.frozen) {
    return;
  }

  // ESPHome-formatted messages already carry "[I][tag:line]:", so don't tag them twice
  char line_buf[256];
  int formatted = 0;
  if (is_preformatted_log_line(message, message_len)) {
    formatted = snprintf(line_buf, sizeof(line_buf), "[+%06.3fs] %.*s\r\n",
                         timestamp_ms / 1000.0f,
                         static_cast<int>(utf8_safe_len(message, std::min(message_len, sizeof(line_buf) - 32))),
                         message);
  } else {
    formatted = snprintf(line_buf, sizeof(line_buf), "[+%06.3fs] [%s] %.*s\r\n",
                         timestamp_ms / 1000.0f,
                         tag,
                         static_cast<int>(utf8_safe_len(message, std::min(message_len, sizeof(line_buf) - 48))),
                         message);
  }

  if (formatted <= 0) {
    return;
  }
  size_t len = std::min(static_cast<size_t>(formatted), sizeof(line_buf) - 1);
  if (len >= 2 && line_buf[len - 1] != '\n') {
    line_buf[len - 2] = '\r';
    line_buf[len - 1] = '\n';
  }

  this->boot_zone_.append(line_buf, len);
}

bool FrameMemo::matches(const uint8_t *data, size_t shown_len, size_t total_len) const {
  return this->count > 0 && this->total == total_len && this->shown == shown_len &&
         std::memcmp(this->bytes, data, shown_len) == 0;
}

void FrameMemo::remember(const uint8_t *data, size_t shown_len, size_t total_len) {
  std::memcpy(this->bytes, data, shown_len);
  this->shown = shown_len;
  this->total = total_len;
  this->count = 1;
}

// 0 = TX, 1 = RX, -1 = anything else (never collapsed).
static int frame_direction_index(const char *direction) {
  if (direction == nullptr) {
    return -1;
  }
  return direction[0] == 'T' ? 0 : (direction[0] == 'R' ? 1 : -1);
}

void FlightLogBuffer::record_frame(uint32_t timestamp_ms, const char *direction, const uint8_t *data, size_t len) {
  if (data == nullptr || len == 0) {
    return;
  }

  // Same two limits as record(): time (BOOT_FREEZE_TIME_MS) here, memory in BootLogZone::append; whichever comes first freezes.
  if (timestamp_ms >= flight_log::BOOT_FREEZE_TIME_MS) {
    this->boot_zone_.frozen = true;
    return;
  }
  if (this->boot_zone_.frozen) {
    return;
  }

  // The whole frame goes into the capture, not just what fits a 256-byte line: the old `char line_buf[256]` cut an 82-byte Hisense
  // frame to about 77 bytes (final validation audit 2026-11-30, case A2). The body is appended in small chunks by
  // frame_hex::format_compact, so there is no big stack buffer and every snprintf stays tiny (nano-printf 256-byte rule).
  const char *dir = (direction != nullptr) ? direction : "??";
  char hdr[48];
  int hdr_len = snprintf(hdr, sizeof(hdr), "[+%06.3fs] %s [%02zuB] ", timestamp_ms / 1000.0f, dir, len);
  if (hdr_len <= 0 || static_cast<size_t>(hdr_len) >= sizeof(hdr)) {
    return;
  }
  this->boot_zone_.append(hdr, static_cast<size_t>(hdr_len));

  const size_t shown = std::min(len, FrameMemo::MAX_BYTES);
  const int d = frame_direction_index(direction);
  if (d >= 0) {
    FrameMemo &memo = this->frame_memo_[d];
    if (memo.matches(data, shown, len)) {
      // Identical to the previous frame in this direction: one short, chronological line instead of the whole frame.
      if (memo.count < 9999) {
        memo.count++;
      }
      char rep[24];
      const int rep_len = snprintf(rep, sizeof(rep), "=prev x%u\r\n", static_cast<unsigned int>(memo.count));
      if (rep_len > 0 && static_cast<size_t>(rep_len) < sizeof(rep)) {
        this->boot_zone_.append(rep, static_cast<size_t>(rep_len));
      }
      return;
    }
    memo.remember(data, shown, len);
  }

  frame_hex::format_compact(data, shown, [this](const char *chunk, size_t n) { this->boot_zone_.append(chunk, n); });
  this->boot_zone_.append("\r\n", 2);
}

void FlightLogBuffer::dump_to(DiagServer &stream) {
  if (!stream.is_client_connected()) {
    return;
  }
  this->boot_zone_.dump_to(stream);
}

void FlightLogBuffer::clear() {
  this->boot_zone_.clear();
  this->frame_memo_[0] = FrameMemo{};
  this->frame_memo_[1] = FrameMemo{};
}

#else  // OPENHVAC_ENABLE_FLIGHT_LOG == 0

void FlightLogBuffer::record(uint32_t, const char *, const char *, size_t) {}
void FlightLogBuffer::record_frame(uint32_t, const char *, const uint8_t *, size_t) {}
void FlightLogBuffer::dump_to(DiagServer &) {}
void FlightLogBuffer::clear() {}

#endif

}  // namespace openhvac_core
}  // namespace esphome
