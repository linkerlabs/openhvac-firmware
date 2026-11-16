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
  if (this->len + len <= flight_log::BOOT_LOG_BUFFER_SIZE) {
    std::memcpy(&this->buffer[this->len], record, len);
    this->len += len;
  } else {
    // If not enough room for the complete record, fill remaining and freeze
    size_t remaining = flight_log::BOOT_LOG_BUFFER_SIZE - this->len;
    if (remaining > 0) {
      std::memcpy(&this->buffer[this->len], record, remaining);
      this->len += remaining;
    }
    this->frozen = true;
  }
}

void BootLogZone::dump_to(DiagServer &stream) const {
  if (this->len > 0) {
    stream.send("=================================================================\r\n");
    char hdr[128];
    snprintf(hdr, sizeof(hdr), "--- [2/3] BOOT HVAC LOG CAPTURE (%zu bytes / first %us) ---\r\n",
             this->len,
             static_cast<unsigned int>(flight_log::BOOT_FREEZE_TIME_MS / 1000));
    stream.send(hdr);
    stream.send("=================================================================\r\n");
    stream.send(reinterpret_cast<const uint8_t *>(this->buffer), this->len);
    stream.send("-----------------------------------------------------------------\r\n\r\n");
  }
}

void RollingLogZone::append(const char *record, size_t len) {
  if (record == nullptr || len == 0 || flight_log::ROLLING_LOG_BUFFER_SIZE == 0) {
    return;
  }
  // If record exceeds buffer size, truncate to fit
  if (len > flight_log::ROLLING_LOG_BUFFER_SIZE) {
    record += (len - flight_log::ROLLING_LOG_BUFFER_SIZE);
    len = flight_log::ROLLING_LOG_BUFFER_SIZE;
  }

  // Make room by advancing tail and skipping partial lines
  while (this->count + len > flight_log::ROLLING_LOG_BUFFER_SIZE) {
    this->wrapped = true;
    this->tail = (this->tail + 1) % flight_log::ROLLING_LOG_BUFFER_SIZE;
    this->count--;
  }

  // If we evicted bytes, seek forward to the next newline boundary so we don't start with a ragged fragment
  if (this->count > 0 && this->buffer[this->tail] != '[') {
    while (this->count > 0 && this->buffer[this->tail] != '\n') {
      this->tail = (this->tail + 1) % flight_log::ROLLING_LOG_BUFFER_SIZE;
      this->count--;
    }
    if (this->count > 0 && this->buffer[this->tail] == '\n') {
      this->tail = (this->tail + 1) % flight_log::ROLLING_LOG_BUFFER_SIZE;
      this->count--;
    }
  }

  // Write record into circular buffer
  for (size_t i = 0; i < len; i++) {
    this->buffer[this->head] = record[i];
    this->head = (this->head + 1) % flight_log::ROLLING_LOG_BUFFER_SIZE;
    this->count++;
  }
}

void RollingLogZone::dump_to(DiagServer &stream, size_t boot_len) const {
  if (this->count > 0 && (this->wrapped || this->count > boot_len)) {
    stream.send("--- RECENT HVAC FLIGHT LOG (Post-Boot Circular FIFO) -----------\r\n");
    char chunk[256];
    size_t chunk_idx = 0;
    size_t cur = this->tail;

    for (size_t i = 0; i < this->count; i++) {
      chunk[chunk_idx++] = this->buffer[cur];
      cur = (cur + 1) % flight_log::ROLLING_LOG_BUFFER_SIZE;

      if (chunk_idx >= sizeof(chunk)) {
        stream.send(reinterpret_cast<const uint8_t *>(chunk), chunk_idx);
        chunk_idx = 0;
      }
    }
    if (chunk_idx > 0) {
      stream.send(reinterpret_cast<const uint8_t *>(chunk), chunk_idx);
    }
    stream.send("-----------------------------------------------------------------\r\n\r\n");
  }
}

void FlightLogBuffer::record(uint32_t timestamp_ms, const char *tag, const char *message, size_t message_len) {
  if (tag == nullptr || message == nullptr || message_len == 0) {
    return;
  }

  // Format record into a stack buffer with safety limits
  char line_buf[256];
  int formatted = snprintf(line_buf, sizeof(line_buf), "[+%06.3fs] [HVAC-LIB] (%s) %.*s\r\n",
                           timestamp_ms / 1000.0f,
                           tag,
                           static_cast<int>(std::min(message_len, sizeof(line_buf) - 64)),
                           message);
  if (formatted <= 0) {
    return;
  }
  size_t len = std::min(static_cast<size_t>(formatted), sizeof(line_buf) - 1);
  if (len >= 2 && line_buf[len - 1] != '\n') {
    line_buf[len - 2] = '\r';
    line_buf[len - 1] = '\n';
  }

  // 1. Zone 1: Boot Log (Frozen after BOOT_FREEZE_TIME_MS)
  if (!this->boot_zone_.frozen) {
    if (timestamp_ms >= flight_log::BOOT_FREEZE_TIME_MS) {
      this->boot_zone_.frozen = true;
    } else {
      this->boot_zone_.append(line_buf, len);
    }
  }

  // 2. Zone 2: Circular Rolling FIFO
  this->rolling_zone_.append(line_buf, len);
}

void FlightLogBuffer::dump_to(DiagServer &stream) {
  if (!stream.is_client_connected()) {
    return;
  }
  this->boot_zone_.dump_to(stream);
  if (this->boot_zone_.frozen) {
    this->rolling_zone_.dump_to(stream, this->boot_zone_.len);
  }
}

void FlightLogBuffer::clear() {
  this->boot_zone_.clear();
  this->rolling_zone_.clear();
}

#else  // OPENHVAC_ENABLE_FLIGHT_LOG == 0

void FlightLogBuffer::record(uint32_t, const char *, const char *, size_t) {}
void FlightLogBuffer::dump_to(DiagServer &) {}
void FlightLogBuffer::clear() {}

#endif

}  // namespace openhvac_core
}  // namespace esphome
