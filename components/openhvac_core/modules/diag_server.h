#pragma once

#include <cstdint>
#include <cstddef>
#include <functional>
#include "../openhvac_config.h"

namespace esphome {
namespace openhvac_core {

class OpenHVACCore;
class BusMonitor;
class TelemetryStreamer;

enum class DiagServerState : uint8_t {
  INACTIVE = 0,
  LISTENING,
  CLIENT_CONNECTED,
  CLOSING
};

class DiagServer {
 public:
  DiagServer() = default;
  ~DiagServer();

  // Initialize TCP server (default port: ports::DIAG_SERVER)
  void init(uint16_t port = ports::DIAG_SERVER);

  // Poll loop: non-blocking accept, client I/O, and inactivity watchdog
  void poll(const std::function<void(DiagServer &)> &on_connect_callback);

  // Cooperative main loop tick: polls server socket, fires banner/history on connect, and drains sniffer
  void loop(OpenHVACCore &core, BusMonitor &bus, TelemetryStreamer &telemetry);

  // Send helpers with non-blocking backpressure protection
  void send(const char *msg);
  void send(const uint8_t *data, size_t len);
  void send_line(const char *key, const char *val);

  // Session & watchdog management
  bool is_active() const { return this->server_fd_ >= 0; }
  bool is_client_connected() const { return this->client_fd_ >= 0; }
  void kick_watchdog(uint32_t extension_ms = timeouts::DIAG_SERVER_WATCHDOG_MS);
  void close_client(const char *reason = nullptr);

  uint16_t get_port() const { return this->port_; }
  uint32_t get_dropped_bytes() const { return this->dropped_bytes_; }

  DiagServerState get_state() const { return this->state_; }
  const char *get_state_name() const;

 private:
  int server_fd_{-1};
  int client_fd_{-1};
  uint16_t port_{ports::DIAG_SERVER};
  uint32_t watchdog_deadline_ms_{0};
  uint32_t dropped_bytes_{0};
  DiagServerState state_{DiagServerState::INACTIVE};
};

}  // namespace openhvac_core
}  // namespace esphome
