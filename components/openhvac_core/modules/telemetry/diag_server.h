#pragma once

#include <cstdint>
#include <cstddef>
#include <functional>
#include "../../openhvac_config.h"
#include "diag_tx.h"

namespace esphome {
namespace openhvac_core {

enum class DiagServerState : uint8_t {
  INACTIVE = 0,
  LISTENING,
  CLIENT_CONNECTED,
  CLOSING
};

struct ClientSession {
  int fd{-1};
  uint32_t watchdog_deadline_ms{0};

  bool is_active() const { return this->fd >= 0; }
  void kick(uint32_t extension_ms, uint32_t now) { this->watchdog_deadline_ms = now + extension_ms; }
  bool is_expired(uint32_t now) const { return this->is_active() && now > this->watchdog_deadline_ms; }
  void reset() { this->fd = -1; this->watchdog_deadline_ms = 0; }
};

class DiagServer;
using DiagConnectCallback = std::function<void(DiagServer &stream)>;

class DiagServer {
 public:
  DiagServer() = default;
  ~DiagServer();

  // Initialize TCP server (default port: ports::DIAG_SERVER)
  void init(uint16_t port = ports::DIAG_SERVER);

  // Set callback triggered whenever a new client connects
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
  bool is_active() const { return this->server_fd_ >= 0; }
  bool is_client_connected() const { return this->session_.is_active(); }
  void kick_watchdog(uint32_t extension_ms = timeouts::DIAG_SERVER_WATCHDOG_MS);
  void close_client(const char *reason = nullptr);

  uint16_t get_port() const { return this->port_; }
  uint32_t get_dropped_bytes() const { return this->dropped_bytes_; }

  DiagServerState get_state() const { return this->state_; }
  const char *get_state_name() const;

 private:
  int server_fd_{-1};
  ClientSession session_{};
  uint16_t port_{ports::DIAG_SERVER};
  uint32_t dropped_bytes_{0};
  int raw_send_(const uint8_t *data, size_t len);
  bool reliable_send_{false};
  uint8_t stall_budget_{0};
  diag_tx::Batch batch_{};
  DiagServerState state_{DiagServerState::INACTIVE};
  DiagConnectCallback on_connect_{nullptr};
};

}  // namespace openhvac_core
}  // namespace esphome
