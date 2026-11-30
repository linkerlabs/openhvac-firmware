#include "flight_log_buffer.h"
#include "diag_server.h"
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

  // Freeze boot zone once cold boot window expires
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

void FlightLogBuffer::record_frame(uint32_t timestamp_ms, const char *direction, const uint8_t *data, size_t len) {
  if (data == nullptr || len == 0) {
    return;
  }

  // Freeze boot zone once cold boot window expires
  if (timestamp_ms >= flight_log::BOOT_FREEZE_TIME_MS) {
    this->boot_zone_.frozen = true;
    return;
  }
  if (this->boot_zone_.frozen) {
    return;
  }

  // The whole frame goes into the capture, not just what fits a 256-byte line: the old `char line_buf[256]` cut an 82-byte Hisense
  // frame to about 77 bytes (24-character header + 3 characters per byte; final validation audit 2026-11-30, case A2).
  // Appending in small chunks needs no big stack buffer, and every snprintf stays tiny (nano-printf 256-byte rule).
  constexpr size_t MAX_FRAME_BYTES = 256;  // same clamp as the live path (DiagOrchestrator::MAX_FRAME_PAYLOAD)
  constexpr size_t CHUNK_BYTES = 32;       // 32 x 3 characters + NUL
  const char *dir = (direction != nullptr) ? direction : "??";
  char hdr[48];
  int hdr_len = snprintf(hdr, sizeof(hdr), "[+%06.3fs] %s [%02zuB] ", timestamp_ms / 1000.0f, dir, len);
  if (hdr_len <= 0 || static_cast<size_t>(hdr_len) >= sizeof(hdr)) {
    return;
  }
  this->boot_zone_.append(hdr, static_cast<size_t>(hdr_len));

  const size_t shown = std::min(len, MAX_FRAME_BYTES);
  char chunk[CHUNK_BYTES * 3 + 1];
  for (size_t i = 0; i < shown; i += CHUNK_BYTES) {
    const size_t n = std::min(CHUNK_BYTES, shown - i);
    size_t used = 0;
    for (size_t k = 0; k < n; k++) {
      int written = snprintf(chunk + used, sizeof(chunk) - used, "%02X ", data[i + k]);
      if (written <= 0) {
        break;
      }
      used += static_cast<size_t>(written);
    }
    this->boot_zone_.append(chunk, used);
  }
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
}

#else  // OPENHVAC_ENABLE_FLIGHT_LOG == 0

void FlightLogBuffer::record(uint32_t, const char *, const char *, size_t) {}
void FlightLogBuffer::record_frame(uint32_t, const char *, const uint8_t *, size_t) {}
void FlightLogBuffer::dump_to(DiagServer &) {}
void FlightLogBuffer::clear() {}

#endif

}  // namespace openhvac_core
}  // namespace esphome
