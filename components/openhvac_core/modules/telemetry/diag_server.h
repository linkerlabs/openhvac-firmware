#pragma once

#include <cstdint>
#include <cstddef>
#include <functional>
#include "../../openhvac_config.h"
#include "diag_link.h"
#include "diag_tx.h"

namespace esphome {
namespace openhvac_core {

enum class DiagServerState : uint8_t {
  INACTIVE = 0,
  LISTENING,
  CLIENT_CONNECTED,
  CLOSING
};

class DiagServer;
using DiagConnectCallback = std::function<void(DiagServer &stream)>;

// The diagnostic stream: one served client, its inactivity watchdog and the send modes for text. Connections, the
// security rule and encryption are DiagLink's job.
class DiagServer {
 public:
  DiagServer() = default;
  ~DiagServer();

  // The rule that decides who is served (nullptr: plain text for everybody). Set before init().
  void set_security(DiagSecurity *security) { this->security_ = security; }

  // Initialize TCP server (default port: ports::DIAG_SERVER)
  void init(uint16_t port = ports::DIAG_SERVER);

  // Set callback triggered whenever a new client is served
  void set_on_connect(DiagConnectCallback cb) { this->on_connect_ = std::move(cb); }

  // Cooperative main loop tick: non-blocking accept (fires on_connect callback), client I/O, inactivity watchdog
  void loop();

  // Send helpers with non-blocking backpressure protection
  void send(const char *msg);
  void send(const uint8_t *data, size_t len);
  void send_line(const char *key, const char *val);
  int send_chunk_nonblocking(const uint8_t *data, size_t len);
  // Scoped opt-in for connect-time text: bounded yield+retry on a full TCP window instead of dropping the tail.
  // Reliable text is coalesced into a 1 KB batch and flushed when the mode ends (or the batch fills).
  void set_reliable_send(bool enable) {
    if (enable) {
      this->stall_budget_ = diag_tx::STALL_BUDGET_TICKS;
    } else {
      this->flush_pending();
    }
    this->reliable_send_ = enable;
  }
  void flush_pending();

  // Session & watchdog management
  bool is_active() const { return this->link_.is_listening(); }
  bool is_client_connected() const { return this->link_.has_client(); }
  bool is_encrypted() const { return this->link_.is_encrypted(); }
  void kick_watchdog(uint32_t extension_ms = timeouts::DIAG_SERVER_WATCHDOG_MS);
  void close_client(const char *reason = nullptr);

  uint16_t get_port() const { return this->port_; }
  uint32_t get_dropped_bytes() const { return this->dropped_bytes_; }

  DiagServerState get_state() const { return this->state_; }
  const char *get_state_name() const;

 private:
  void handle_event_(const DiagLinkEvent &event);
  void forget_client_();
  int raw_send_(const uint8_t *data, size_t len);

  DiagLink link_;
  DiagSecurity *security_{nullptr};
  uint32_t watchdog_deadline_ms_{0};
  uint32_t last_refusal_log_ms_{0};
  bool refusal_logged_{false};
  uint16_t port_{ports::DIAG_SERVER};
  uint32_t dropped_bytes_{0};
  bool reliable_send_{false};
  uint8_t stall_budget_{0};
  diag_tx::Batch batch_{};
  DiagServerState state_{DiagServerState::INACTIVE};
  DiagConnectCallback on_connect_{nullptr};
};

}  // namespace openhvac_core
}  // namespace esphome
