#pragma once

#include <cstdint>
#include <cstddef>
#include <functional>

namespace esphome {
namespace openhvac_core {

class DiagStream {
 public:
  DiagStream() = default;
  ~DiagStream();

  // Initialize TCP server (default port: 8888)
  void init(uint16_t port = 8888);

  // Poll loop: non-blocking accept, client I/O, and 10-second inactivity watchdog
  void poll(const std::function<void(DiagStream &)> &on_connect_callback);

  // Send helpers with non-blocking backpressure protection
  void send(const char *msg);
  void send(const uint8_t *data, size_t len);
  void send_line(const char *key, const char *val);

  // Session & watchdog management
  bool is_active() const { return this->server_fd_ >= 0; }
  bool is_client_connected() const { return this->client_fd_ >= 0; }
  void kick_watchdog(uint32_t extension_ms = 10000);
  void close_client(const char *reason = nullptr);

  uint16_t get_port() const { return this->port_; }
  uint32_t get_dropped_bytes() const { return this->dropped_bytes_; }

 private:
  int server_fd_{-1};
  int client_fd_{-1};
  uint16_t port_{8888};
  uint32_t watchdog_deadline_ms_{0};
  uint32_t dropped_bytes_{0};
};

}  // namespace openhvac_core
}  // namespace esphome
