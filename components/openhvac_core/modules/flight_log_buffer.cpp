#include "flight_log_buffer.h"
#include "diag_server.h"
#include <cstdio>
#include <cstring>
#include <algorithm>

namespace esphome {
namespace openhvac_core {

#if OPENHVAC_ENABLE_FLIGHT_LOG

void FlightLogBuffer::append_boot_record(const char *record, size_t len) {
  if (this->boot_frozen_ || record == nullptr || len == 0) {
    return;
  }
  if (this->boot_len_ + len <= flight_log::BOOT_LOG_BUFFER_SIZE) {
    std::memcpy(&this->boot_buffer_[this->boot_len_], record, len);
    this->boot_len_ += len;
  } else {
    // If not enough room for the complete record, fill remaining and freeze
    size_t remaining = flight_log::BOOT_LOG_BUFFER_SIZE - this->boot_len_;
    if (remaining > 0) {
      std::memcpy(&this->boot_buffer_[this->boot_len_], record, remaining);
      this->boot_len_ += remaining;
    }
    this->boot_frozen_ = true;
  }
}

void FlightLogBuffer::append_rolling_record(const char *record, size_t len) {
  if (record == nullptr || len == 0 || flight_log::ROLLING_LOG_BUFFER_SIZE == 0) {
    return;
  }
  // If record exceeds buffer size, truncate to fit
  if (len > flight_log::ROLLING_LOG_BUFFER_SIZE) {
    record += (len - flight_log::ROLLING_LOG_BUFFER_SIZE);
    len = flight_log::ROLLING_LOG_BUFFER_SIZE;
  }

  // Make room by advancing tail and skipping partial lines
  while (this->rolling_count_ + len > flight_log::ROLLING_LOG_BUFFER_SIZE) {
    this->rolling_wrapped_ = true;
    // Advance tail by 1 byte
    this->rolling_tail_ = (this->rolling_tail_ + 1) % flight_log::ROLLING_LOG_BUFFER_SIZE;
    this->rolling_count_--;
  }

  // If we evicted bytes, seek forward to the next newline boundary so we don't start with a ragged fragment
  if (this->rolling_count_ > 0 && this->rolling_buffer_[this->rolling_tail_] != '[') {
    while (this->rolling_count_ > 0 && this->rolling_buffer_[this->rolling_tail_] != '\n') {
      this->rolling_tail_ = (this->rolling_tail_ + 1) % flight_log::ROLLING_LOG_BUFFER_SIZE;
      this->rolling_count_--;
    }
    if (this->rolling_count_ > 0 && this->rolling_buffer_[this->rolling_tail_] == '\n') {
      this->rolling_tail_ = (this->rolling_tail_ + 1) % flight_log::ROLLING_LOG_BUFFER_SIZE;
      this->rolling_count_--;
    }
  }

  // Write record into circular buffer
  for (size_t i = 0; i < len; i++) {
    this->rolling_buffer_[this->rolling_head_] = record[i];
    this->rolling_head_ = (this->rolling_head_ + 1) % flight_log::ROLLING_LOG_BUFFER_SIZE;
    this->rolling_count_++;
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
  if (!this->boot_frozen_) {
    if (timestamp_ms >= flight_log::BOOT_FREEZE_TIME_MS) {
      this->boot_frozen_ = true;
    } else {
      this->append_boot_record(line_buf, len);
    }
  }

  // 2. Zone 2: Circular Rolling FIFO
  this->append_rolling_record(line_buf, len);
}

void FlightLogBuffer::dump_to(DiagServer &stream) {
  if (!stream.is_client_connected()) {
    return;
  }

  // 1. Dump Zone 1: Initial Boot Handshake
  if (this->boot_len_ > 0) {
    stream.send("=================================================================\r\n");
    char hdr[128];
    snprintf(hdr, sizeof(hdr), "--- [2/3] BOOT HVAC LOG CAPTURE (%zu bytes / first %us) ---\r\n",
             this->boot_len_,
             static_cast<unsigned int>(flight_log::BOOT_FREEZE_TIME_MS / 1000));
    stream.send(hdr);
    stream.send("=================================================================\r\n");
    stream.send(reinterpret_cast<const uint8_t *>(this->boot_buffer_), this->boot_len_);
    stream.send("-----------------------------------------------------------------\r\n\r\n");
  }

  // 2. Dump Zone 2: Recent Rolling Flight Recorder
  // De-duplication rule: Only dump rolling buffer if boot is frozen AND either:
  // a) the rolling buffer has wrapped around, OR
  // b) it contains logs generated AFTER the boot capture was frozen
  if (this->boot_frozen_ && this->rolling_count_ > 0 && (this->rolling_wrapped_ || this->rolling_count_ > this->boot_len_)) {
    stream.send("--- RECENT HVAC FLIGHT LOG (Post-Boot Circular FIFO) -----------\r\n");
    char chunk[256];
    size_t chunk_idx = 0;
    size_t cur = this->rolling_tail_;

    for (size_t i = 0; i < this->rolling_count_; i++) {
      chunk[chunk_idx++] = this->rolling_buffer_[cur];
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

void FlightLogBuffer::clear() {
  this->boot_len_ = 0;
  this->boot_frozen_ = false;
  this->rolling_head_ = 0;
  this->rolling_tail_ = 0;
  this->rolling_count_ = 0;
  this->rolling_wrapped_ = false;
}

#else  // OPENHVAC_ENABLE_FLIGHT_LOG == 0

void FlightLogBuffer::record(uint32_t, const char *, const char *, size_t) {}
void FlightLogBuffer::dump_to(DiagServer &) {}
void FlightLogBuffer::clear() {}

#endif

}  // namespace openhvac_core
}  // namespace esphome
