#pragma once

#include <cstdint>
#include <functional>

namespace esphome {
namespace openhvac_core {

class DiagStream {
 public:
  DiagStream() = default;
  ~DiagStream();

  void init(uint16_t port = 8023);
  void poll(const std::function<void(DiagStream &)> &banner_callback);
  void send(const char *msg);
  void send_line(const char *key, const char *val);

  bool is_active() const { return this->server_fd_ >= 0; }

 private:
  int server_fd_{-1};
  int client_fd_{-1};
};

}  // namespace openhvac_core
}  // namespace esphome
