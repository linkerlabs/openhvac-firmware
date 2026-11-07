#include "diag_stream.h"
#include <cstdio>
#include <cstring>
#include "esphome/core/log.h"

#ifdef USE_ESP32
#include <lwip/sockets.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#endif

namespace esphome {
namespace openhvac_core {

static const char *const TAG = "openhvac.diag_tcp";

DiagStream::~DiagStream() {
#ifdef USE_ESP32
  if (this->client_fd_ >= 0) {
    close(this->client_fd_);
    this->client_fd_ = -1;
  }
  if (this->server_fd_ >= 0) {
    close(this->server_fd_);
    this->server_fd_ = -1;
  }
#endif
}

void DiagStream::init(uint16_t port) {
#ifdef USE_ESP32
  if (this->server_fd_ >= 0) {
    return;
  }

  this->server_fd_ = socket(AF_INET, SOCK_STREAM, 0);
  if (this->server_fd_ < 0) {
    ESP_LOGW(TAG, "Failed to create diagnostic TCP socket");
    return;
  }

  int opt = 1;
  setsockopt(this->server_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
  fcntl(this->server_fd_, F_SETFL, O_NONBLOCK);

  struct sockaddr_in serv_addr{};
  serv_addr.sin_family = AF_INET;
  serv_addr.sin_addr.s_addr = htonl(INADDR_ANY);
  serv_addr.sin_port = htons(port);

  if (bind(this->server_fd_, (struct sockaddr *)&serv_addr, sizeof(serv_addr)) < 0) {
    ESP_LOGW(TAG, "Failed to bind diagnostic TCP socket to port %u", port);
    close(this->server_fd_);
    this->server_fd_ = -1;
    return;
  }

  if (listen(this->server_fd_, 1) < 0) {
    ESP_LOGW(TAG, "Failed to listen on diagnostic TCP socket");
    close(this->server_fd_);
    this->server_fd_ = -1;
    return;
  }

  ESP_LOGI(TAG, "Diagnostic TCP Server active on port %u", port);
#endif
}

void DiagStream::poll(const std::function<void(DiagStream &)> &banner_callback) {
#ifdef USE_ESP32
  if (this->server_fd_ < 0) {
    return;
  }

  struct sockaddr_in client_addr{};
  socklen_t addr_len = sizeof(client_addr);
  int new_client = accept(this->server_fd_, (struct sockaddr *)&client_addr, &addr_len);
  if (new_client >= 0) {
    if (this->client_fd_ >= 0) {
      close(this->client_fd_);
    }
    this->client_fd_ = new_client;
    fcntl(this->client_fd_, F_SETFL, O_NONBLOCK);
    ESP_LOGI(TAG, "Diagnostic TCP client connected from %s", inet_ntoa(client_addr.sin_addr));

    if (banner_callback) {
      banner_callback(*this);
    }

    // On-demand one-shot snapshot: flush, close socket immediately to release DRAM buffers
    close(this->client_fd_);
    this->client_fd_ = -1;
  }
#endif
}

void DiagStream::send(const char *msg) {
#ifdef USE_ESP32
  if (this->client_fd_ < 0 || msg == nullptr) {
    return;
  }
  size_t len = strlen(msg);
  size_t sent = 0;
  while (sent < len) {
    int res = ::send(this->client_fd_, msg + sent, len - sent, 0);
    if (res < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        break;
      }
      close(this->client_fd_);
      this->client_fd_ = -1;
      return;
    }
    sent += res;
  }
#endif
}

void DiagStream::send_line(const char *key, const char *val) {
#ifdef USE_ESP32
  char line[320];
  snprintf(line, sizeof(line), " %-17s: %s\r\n", key, val);
  this->send(line);
#endif
}

}  // namespace openhvac_core
}  // namespace esphome
