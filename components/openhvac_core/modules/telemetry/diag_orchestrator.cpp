#include "diag_orchestrator.h"
#include "diag_server.h"
#include "flight_log_buffer.h"
#include <cstdio>
#include <cstring>
#include <algorithm>

namespace esphome {
namespace openhvac_core {

const char *orchestrator_phase_to_string(OrchestratorPhase phase) {
  switch (phase) {
    case OrchestratorPhase::IDLE:              return "IDLE";
    case OrchestratorPhase::REPLAY_BOOT_LOG:   return "REPLAY_BOOT_LOG";
    case OrchestratorPhase::DRAIN_HOLD_BUFFER: return "DRAIN_HOLD_BUFFER";
    case OrchestratorPhase::LIVE_STREAMING:    return "LIVE_STREAMING";
    default:                                   return "UNKNOWN";
  }
}

void DiagOrchestrator::setup(DiagServer *server, FlightLogBuffer *flight_log) {
  this->server_ = server;
  this->flight_log_ = flight_log;
  this->reset_session_state();
  this->phase_ = OrchestratorPhase::IDLE;
}

void DiagOrchestrator::reset_session_state() {
  this->replay_cursor_ = 0;
  this->drain_started_ = false;
  this->dropped_frames_ = 0;
  this->suppressed_writes_ = 0;
  this->hold_head_ = 0;
  this->hold_count_ = 0;
}

// Connect-time text is multi-KB and must arrive intact: let DiagServer yield briefly on a full TCP window
// instead of dropping the tail. Live producers never use this (they stay strictly non-blocking).
void DiagOrchestrator::send_reliable(const char *text) {
  if (this->server_ == nullptr || text == nullptr) {
    return;
  }
  this->server_->set_reliable_send(true);
  this->server_->send(text);
  this->server_->set_reliable_send(false);
}

void DiagOrchestrator::on_client_connected(BannerEmitter banner_emitter) {
  this->reset_session_state();

  const bool has_boot_log = this->flight_log_ != nullptr && this->flight_log_->get_boot_bytes_used() > 0;

  // Take the semaphore BEFORE any byte is emitted so nothing can interleave with the banner.
  this->phase_ = has_boot_log ? OrchestratorPhase::REPLAY_BOOT_LOG : OrchestratorPhase::DRAIN_HOLD_BUFFER;

  if (this->server_ == nullptr) {
    return;
  }

  if (banner_emitter != nullptr) {
    this->server_->set_reliable_send(true);
    banner_emitter(*this->server_);
    this->server_->set_reliable_send(false);
  }

  if (has_boot_log) {
    char hdr[128];
    snprintf(hdr, sizeof(hdr), "--- BOOT HVAC LOG CAPTURE (%zu bytes / first %us) ---\r\n",
             this->flight_log_->get_boot_bytes_used(),
             static_cast<unsigned int>(flight_log::BOOT_FREEZE_TIME_MS / 1000));
    this->send_reliable("=================================================================\r\n");
    this->send_reliable(hdr);
    this->send_reliable("=================================================================\r\n");
  }
}

void DiagOrchestrator::on_client_disconnected() {
  this->phase_ = OrchestratorPhase::IDLE;
  this->reset_session_state();
}

DiagServer *DiagOrchestrator::live_stream() {
  if (this->server_ == nullptr || !this->server_->is_client_connected()) {
    return nullptr;
  }
  if (this->is_semaphore_held()) {
    this->suppressed_writes_++;
    return nullptr;
  }
  return this->server_;
}

void DiagOrchestrator::push_held_frame(uint32_t timestamp_ms, const char *direction, const uint8_t *data, size_t len) {
  if (this->hold_count_ >= MAX_HELD_FRAMES) {
    // Queue full: evict the oldest frame and account for it
    this->hold_head_ = (this->hold_head_ + 1) % MAX_HELD_FRAMES;
    this->hold_count_--;
    this->dropped_frames_++;
  }
  HeldFrame &f = this->hold_queue_[(this->hold_head_ + this->hold_count_) % MAX_HELD_FRAMES];
  f.timestamp_ms = timestamp_ms;
  strncpy(f.direction, direction != nullptr ? direction : "??", sizeof(f.direction) - 1);
  f.direction[sizeof(f.direction) - 1] = '\0';
  f.len = static_cast<uint16_t>(std::min(len, MAX_FRAME_PAYLOAD));
  std::memcpy(f.data, data, f.len);
  this->hold_count_++;
}

bool DiagOrchestrator::pop_held_frame(HeldFrame &frame) {
  if (this->hold_count_ == 0) {
    return false;
  }
  frame = this->hold_queue_[this->hold_head_];
  this->hold_head_ = (this->hold_head_ + 1) % MAX_HELD_FRAMES;
  this->hold_count_--;
  return true;
}

void DiagOrchestrator::format_and_send_frame(uint32_t timestamp_ms, const char *direction, const uint8_t *data, size_t len) {
  if (this->server_ == nullptr || !this->server_->is_client_connected()) {
    return;
  }
  len = std::min(len, MAX_FRAME_PAYLOAD);

  char buf[FRAME_LINE_MAX];
  // Integer seconds.millis: exact at any uptime (float32 loses ms resolution after ~4.5h)
  int offset = snprintf(buf, sizeof(buf), "[+%02lu.%03lus] %s [%02uB] ",
                        static_cast<unsigned long>(timestamp_ms / 1000),
                        static_cast<unsigned long>(timestamp_ms % 1000),
                        direction != nullptr ? direction : "??",
                        static_cast<unsigned int>(len));
  if (offset <= 0 || static_cast<size_t>(offset) >= sizeof(buf)) {
    return;
  }
  // FRAME_LINE_MAX guarantees room for header + len * 3 + CRLF + NUL
  static const char HEX_DIGITS[] = "0123456789ABCDEF";
  for (size_t i = 0; i < len; i++) {
    buf[offset++] = HEX_DIGITS[data[i] >> 4];
    buf[offset++] = HEX_DIGITS[data[i] & 0x0F];
    buf[offset++] = ' ';
  }
  buf[offset++] = '\r';
  buf[offset++] = '\n';
  buf[offset] = '\0';

  this->server_->kick_watchdog(timeouts::DIAG_SERVER_WATCHDOG_MS);
  this->server_->send(buf);
}

void DiagOrchestrator::post_bus_frame(uint32_t timestamp_ms, const char *direction, const uint8_t *data, size_t len) {
  if (data == nullptr || len == 0 || this->server_ == nullptr || !this->server_->is_client_connected()) {
    return;
  }
  if (this->is_semaphore_held()) {
    this->push_held_frame(timestamp_ms, direction, data, len);
  } else {
    this->format_and_send_frame(timestamp_ms, direction, data, len);
  }
}

void DiagOrchestrator::post_line(const char *line) {
  if (line != nullptr) {
    this->post_line(line, strlen(line));
  }
}

void DiagOrchestrator::post_line(const char *line, size_t len) {
  if (line == nullptr || len == 0) {
    return;
  }
  DiagServer *live = this->live_stream();
  if (live != nullptr) {
    live->send(reinterpret_cast<const uint8_t *>(line), len);
  }
}

void DiagOrchestrator::loop() {
  if (this->server_ == nullptr || !this->server_->is_client_connected()) {
    if (this->phase_ != OrchestratorPhase::IDLE) {
      this->on_client_disconnected();
    }
    return;
  }

  switch (this->phase_) {
    case OrchestratorPhase::IDLE:
    case OrchestratorPhase::LIVE_STREAMING:
      break;
    case OrchestratorPhase::REPLAY_BOOT_LOG:
      this->tick_replay_boot_log();
      break;
    case OrchestratorPhase::DRAIN_HOLD_BUFFER:
      this->tick_drain_hold_buffer();
      break;
  }
}

void DiagOrchestrator::tick_replay_boot_log() {
  const char *buf = (this->flight_log_ != nullptr) ? this->flight_log_->get_boot_buffer() : nullptr;
  const size_t total_len = (this->flight_log_ != nullptr) ? this->flight_log_->get_boot_bytes_used() : 0;

  if (buf != nullptr && this->replay_cursor_ < total_len) {
    const size_t to_send = std::min(total_len - this->replay_cursor_, CHUNK_SIZE);
    const int sent = this->server_->send_chunk_nonblocking(
        reinterpret_cast<const uint8_t *>(buf + this->replay_cursor_), to_send);
    if (sent < 0) {
      // Fatal socket error (DiagServer already closed the session)
      this->on_client_disconnected();
    } else if (sent > 0) {
      this->replay_cursor_ += static_cast<size_t>(sent);
      // Replay progress counts as client activity so a slow link cannot trip the inactivity watchdog
      this->server_->kick_watchdog(timeouts::DIAG_SERVER_WATCHDOG_MS);
    }
    // sent == 0: socket window full, yield and retry next tick
    return;
  }

  this->send_reliable("-----------------------------------------------------------------\r\n\r\n");
  this->phase_ = OrchestratorPhase::DRAIN_HOLD_BUFFER;
}

void DiagOrchestrator::tick_drain_hold_buffer() {
  if (!this->drain_started_) {
    this->send_reliable("--- LIVE BUS SNIFFER ACTIVE (10s Inactivity Watchdog) ---\r\n\r\n");
    this->drain_started_ = true;
  }

  HeldFrame f;
  for (size_t i = 0; i < DRAIN_FRAMES_PER_TICK && this->pop_held_frame(f); i++) {
    this->format_and_send_frame(f.timestamp_ms, f.direction, f.data, f.len);
  }

  if (this->hold_count_ == 0) {
    this->emit_gate_summary();
    this->phase_ = OrchestratorPhase::LIVE_STREAMING;
  }
}

void DiagOrchestrator::emit_gate_summary() {
  if (this->dropped_frames_ == 0 && this->suppressed_writes_ == 0) {
    return;
  }
  char note[128];
  snprintf(note, sizeof(note), "[replay gate: %u frame(s) evicted, %u log/status line(s) suppressed]\r\n",
           static_cast<unsigned int>(this->dropped_frames_),
           static_cast<unsigned int>(this->suppressed_writes_));
  this->send_reliable(note);
  this->dropped_frames_ = 0;
  this->suppressed_writes_ = 0;
}

}  // namespace openhvac_core
}  // namespace esphome
