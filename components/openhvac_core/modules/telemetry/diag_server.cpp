#include "diag_server.h"
#include <cstdio>
#include <cstring>
#include "../utils/timer_math.h"
#include "../utils/utf8_safe.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"

#ifdef USE_ESP32
#include "diag_net_lwip.h"
#endif

namespace esphome {
namespace openhvac_core {

static const char *const TAG = "openhvac.diag_server";

const char *DiagServer::get_state_name() const {
  switch (this->state_) {
    case DiagServerState::INACTIVE:         return "Inactive";
    case DiagServerState::LISTENING:        return "Listening";
    case DiagServerState::CLIENT_CONNECTED: return "Client Connected";
    case DiagServerState::CLOSING:          return "Closing";
    default:                                return "Unknown";
  }
}

DiagServer::~DiagServer() {
  this->close_client("Destroyed");
  this->link_.shutdown();
  this->state_ = DiagServerState::INACTIVE;
}

void DiagServer::init(uint16_t port) {
#ifdef USE_ESP32
  if (this->link_.is_listening()) {
    return;
  }
  this->port_ = port;
  this->link_.bind(&lwip_diag_net(), this->security_);
  if (!this->link_.listen(port)) {
    ESP_LOGW(TAG, "Failed to open diagnostic TCP port %u", port);
    this->state_ = DiagServerState::INACTIVE;
    return;
  }
  this->state_ = DiagServerState::LISTENING;
  ESP_LOGI(TAG, "Diagnostic TCP Server active on port %u (10s session watchdog)", port);
#endif
}

void DiagServer::loop() {
  if (!this->link_.is_listening()) {
    return;
  }

  // 1. Connections: new clients, handshakes, security changes
  const DiagLinkEvent event = this->link_.tick(millis());
  this->handle_event_(event);
  if (event.opened) {
    return;
  }

  // 2. Manage the served client (poll input & check watchdog)
  if (this->link_.has_client()) {
    uint8_t rx_buf[32];
    const int n = this->link_.read(rx_buf, sizeof(rx_buf));
    if (n > 0) {
      // Keystroke / input received: refresh watchdog
      this->kick_watchdog(timeouts::DIAG_SERVER_WATCHDOG_MS);
      if (rx_buf[0] == 'q' || rx_buf[0] == 'Q' || rx_buf[0] == 0x03 || rx_buf[0] == 0x04) {
        this->close_client("User requested quit (q/Ctrl+C)");
        return;
      }
    } else if (n < 0) {
      this->close_client("Client closed the connection or sent an invalid frame");
      return;
    }

    // Check 10-second watchdog
    if (deadline_reached(millis(), this->watchdog_deadline_ms_ + 1)) {  // + 1: only after the deadline
      this->send("\r\n[OpenHVAC: Diagnostic session timeout (10s inactivity) - Auto Disconnected]\r\n");
      this->close_client("10s Inactivity Watchdog Expired");
    }
  }
}

void DiagServer::handle_event_(const DiagLinkEvent &event) {
  if (event.closed != nullptr) {
    this->forget_client_();
    ESP_LOGI(TAG, "Closing diagnostic client: %s", event.closed);
  }
  // A LAN client can fail as often as it likes: one line per 10 s at most.
  if (event.refused != nullptr && (!this->refusal_logged_ || has_elapsed(millis(), this->last_refusal_log_ms_, 10000))) {
    this->refusal_logged_ = true;
    this->last_refusal_log_ms_ = millis();
    const uint8_t *ip = reinterpret_cast<const uint8_t *>(&event.refused_ip);
    ESP_LOGW(TAG, "Diagnostic client %u.%u.%u.%u refused: %s", ip[0], ip[1], ip[2], ip[3], event.refused);
  }
  if (event.opened) {
    this->state_ = DiagServerState::CLIENT_CONNECTED;
    const uint32_t address = this->link_.client_ip();
    const uint8_t *ip = reinterpret_cast<const uint8_t *>(&address);
    ESP_LOGI(TAG, "Diagnostic client connected from %u.%u.%u.%u on port %u (%s)", ip[0], ip[1], ip[2], ip[3],
             this->port_, this->link_.is_encrypted() ? "encrypted" : "plain");

    // Initialize inactivity watchdog
    this->kick_watchdog(timeouts::DIAG_SERVER_WATCHDOG_MS);

    // Stream initial snapshot
    if (this->on_connect_) {
      this->on_connect_(*this);
    }
  }
}

void DiagServer::kick_watchdog(uint32_t extension_ms) {
  this->watchdog_deadline_ms_ = millis() + extension_ms;
}

void DiagServer::forget_client_() {
  this->batch_.clear();
  this->state_ = this->link_.is_listening() ? DiagServerState::LISTENING : DiagServerState::INACTIVE;
}

void DiagServer::close_client(const char *reason) {
  if (this->link_.has_client()) {
    this->state_ = DiagServerState::CLOSING;
    if (reason != nullptr) {
      ESP_LOGI(TAG, "Closing diagnostic client: %s", reason);
    }
    this->link_.drop_client();
    this->forget_client_();
  }
}

void DiagServer::send(const char *msg) {
  if (msg != nullptr) {
    this->send(reinterpret_cast<const uint8_t *>(msg), strlen(msg));
  }
}

void DiagServer::send(const uint8_t *data, size_t len) {
  if (!this->link_.has_client() || data == nullptr || len == 0) {
    return;
  }

  if (this->reliable_send_) {
    // Connect-time text: coalesce tiny pieces into few large writes (see diag_tx.h), flush whenever full.
    while (len > 0 && this->link_.has_client()) {
      const size_t n = this->batch_.append(data, len);
      data += n;
      len -= n;
      if (this->batch_.full()) {
        this->flush_pending();
      }
    }
    return;
  }

  // Live path: strictly non-blocking, a full window drops the rest (accounted in dropped_bytes_)
  this->flush_pending();
  uint8_t no_budget = 0;
  bool fatal = false;
  const size_t sent = diag_tx::send_all(
      [this](const uint8_t *p, size_t n) { return this->raw_send_(p, n); }, []() {}, data, len, &no_budget, &fatal);
  this->dropped_bytes_ += static_cast<uint32_t>(len - sent);
  if (fatal) {
    this->close_client("Send failed (broken pipe / connection reset)");
  }
}

// 0 = would block, < 0 = fatal, > 0 = bytes accepted
int DiagServer::raw_send_(const uint8_t *data, size_t len) { return this->link_.write(data, len); }

void DiagServer::flush_pending() {
  if (this->batch_.empty()) {
    return;
  }
  bool fatal = false;
  size_t sent = 0;
  if (this->link_.has_client()) {
    // Total stall is bounded by stall_budget_ (<= 6 ticks of 10 ms per reliable window); partial sends continue
    sent = diag_tx::send_all(
        [this](const uint8_t *p, size_t n) { return this->raw_send_(p, n); },
        []() {
#ifdef USE_ESP32
          vTaskDelay(1);
#endif
        },
        this->batch_.data(), this->batch_.size(), &this->stall_budget_, &fatal);
  }
  this->dropped_bytes_ += static_cast<uint32_t>(this->batch_.size() - sent);
  this->batch_.clear();
  if (fatal) {
    this->close_client("Send failed (broken pipe / connection reset)");
  }
}

int DiagServer::send_chunk_nonblocking(const uint8_t *data, size_t len) {
  if (!this->link_.has_client() || data == nullptr || len == 0) {
    return 0;
  }
  const int res = this->raw_send_(data, len);
  if (res < 0) {
    this->close_client("Send failed (broken pipe / connection reset)");
    return -1;
  }
  return res;
}

void DiagServer::send_line(const char *key, const char *val) {
  char line[320];
  const int n = snprintf(line, sizeof(line), " %-17s: %s\r\n", key, val);
  if (n >= static_cast<int>(sizeof(line))) {
    // Clipped by snprintf: end on a UTF-8 character boundary and keep the CRLF
    const size_t cut = utf8_safe_len(line, sizeof(line) - 3);
    line[cut] = '\r';
    line[cut + 1] = '\n';
    line[cut + 2] = '\0';
  }
  this->send(line);
}

}  // namespace openhvac_core
}  // namespace esphome
