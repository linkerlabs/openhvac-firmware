#include "flight_log_buffer.h"
#include "diag_server.h"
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

  // Shaved UART logging format:
  // If message already starts with ESPHome log level bracket '[',
  // avoid double-tagging and format directly as authentic shaved UART: [+00.812s] [I][tag:line]: msg
  char line_buf[256];
  int formatted = 0;
  if (message[0] == '[') {
    formatted = snprintf(line_buf, sizeof(line_buf), "[+%06.3fs] %.*s\r\n",
                         timestamp_ms / 1000.0f,
                         static_cast<int>(std::min(message_len, sizeof(line_buf) - 32)),
                         message);
  } else {
    formatted = snprintf(line_buf, sizeof(line_buf), "[+%06.3fs] [%s] %.*s\r\n",
                         timestamp_ms / 1000.0f,
                         tag,
                         static_cast<int>(std::min(message_len, sizeof(line_buf) - 48)),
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

  char line_buf[256];
  const char *dir = (direction != nullptr) ? direction : "??";
  int offset = snprintf(line_buf, sizeof(line_buf), "[+%06.3fs] %s [%02zuB] ",
                        timestamp_ms / 1000.0f, dir, len);
  if (offset <= 0 || static_cast<size_t>(offset) >= sizeof(line_buf)) {
    return;
  }

  for (size_t i = 0; i < len; i++) {
    if (static_cast<size_t>(offset) + 4 >= sizeof(line_buf)) {
      break;
    }
    int written = snprintf(line_buf + offset, sizeof(line_buf) - offset, "%02X ", data[i]);
    if (written <= 0 || static_cast<size_t>(offset + written) >= sizeof(line_buf)) {
      break;
    }
    offset += written;
  }

  if (static_cast<size_t>(offset) + 3 <= sizeof(line_buf)) {
    line_buf[offset++] = '\r';
    line_buf[offset++] = '\n';
    line_buf[offset] = '\0';
  } else if (sizeof(line_buf) >= 3) {
    line_buf[sizeof(line_buf) - 3] = '\r';
    line_buf[sizeof(line_buf) - 2] = '\n';
    line_buf[sizeof(line_buf) - 1] = '\0';
    offset = sizeof(line_buf) - 1;
  }

  this->boot_zone_.append(line_buf, offset);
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
