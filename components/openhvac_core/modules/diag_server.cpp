#include "diag_server.h"
#include "boot_banner.h"
#include "bus_monitor.h"
#include "telemetry_streamer.h"
#include <cstdio>
#include <cstring>
#include "esphome/core/log.h"
#include "esphome/core/hal.h"

#ifdef USE_ESP32
#include <lwip/sockets.h>
#include <netinet/tcp.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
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
#ifdef USE_ESP32
  if (this->server_fd_ >= 0) {
    close(this->server_fd_);
    this->server_fd_ = -1;
  }
#endif
  this->state_ = DiagServerState::INACTIVE;
}

void DiagServer::init(uint16_t port) {
#ifdef USE_ESP32
  if (this->server_fd_ >= 0) {
    return;
  }

  this->port_ = port;
  this->server_fd_ = socket(AF_INET, SOCK_STREAM, 0);
  if (this->server_fd_ < 0) {
    ESP_LOGW(TAG, "Failed to create diagnostic TCP socket on port %u", port);
    this->state_ = DiagServerState::INACTIVE;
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
    this->state_ = DiagServerState::INACTIVE;
    return;
  }

  if (listen(this->server_fd_, 1) < 0) {
    ESP_LOGW(TAG, "Failed to listen on diagnostic TCP socket (port %u)", port);
    close(this->server_fd_);
    this->server_fd_ = -1;
    this->state_ = DiagServerState::INACTIVE;
    return;
  }

  this->state_ = DiagServerState::LISTENING;
  ESP_LOGI(TAG, "Diagnostic TCP Server active on port %u (10s session watchdog)", port);
#endif
}

void DiagServer::poll(const std::function<void(DiagServer &)> &on_connect_callback) {
#ifdef USE_ESP32
  if (this->server_fd_ < 0) {
    return;
  }

  // 1. Accept new incoming client connection
  struct sockaddr_in client_addr{};
  socklen_t addr_len = sizeof(client_addr);
  int new_client = accept(this->server_fd_, (struct sockaddr *)&client_addr, &addr_len);
  if (new_client >= 0) {
    if (this->client_fd_ >= 0) {
      this->close_client("Superseded by new incoming connection");
    }
    this->client_fd_ = new_client;
    this->state_ = DiagServerState::CLIENT_CONNECTED;
    fcntl(this->client_fd_, F_SETFL, O_NONBLOCK);
    int nodelay = 1;
    setsockopt(this->client_fd_, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
    ESP_LOGI(TAG, "Diagnostic client connected from %s on port %u", inet_ntoa(client_addr.sin_addr), this->port_);

    // Initialize inactivity watchdog
    this->kick_watchdog(timeouts::DIAG_SERVER_WATCHDOG_MS);

    // Stream initial snapshot
    if (on_connect_callback) {
      on_connect_callback(*this);
    }
    this->send("\r\n--- LIVE BUS SNIFFER ACTIVE (10s Inactivity Watchdog) ---\r\n\r\n");
    return;
  }

  // 2. Manage active connected client (poll input & check watchdog)
  if (this->client_fd_ >= 0) {
    char rx_buf[32];
    int n = recv(this->client_fd_, rx_buf, sizeof(rx_buf) - 1, MSG_DONTWAIT);
    if (n > 0) {
      // Keystroke / input received: refresh watchdog
      this->kick_watchdog(timeouts::DIAG_SERVER_WATCHDOG_MS);
      rx_buf[n] = '\0';
      if (rx_buf[0] == 'q' || rx_buf[0] == 'Q' || rx_buf[0] == 0x03 || rx_buf[0] == 0x04) {
        this->close_client("User requested quit (q/Ctrl+C)");
        return;
      }
    } else if (n == 0) {
      this->close_client("Client closed connection gracefully (FIN)");
      return;
    } else {
      if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
        this->close_client("Socket error / reset");
        return;
      }
    }

    // Check 10-second watchdog
    if (millis() > this->watchdog_deadline_ms_) {
      this->send("\r\n[OpenHVAC: Diagnostic session timeout (10s inactivity) - Auto Disconnected]\r\n");
      this->close_client("10s Inactivity Watchdog Expired");
    }
  }
#endif
}

void DiagServer::loop(OpenHVACCore &core, BusMonitor &bus, TelemetryStreamer &telemetry) {
  this->poll([&core, &bus, &telemetry](DiagServer &stream) {
    BootBanner::dump(core, &stream);
    telemetry.get_flight_log().dump_to(stream);
    bus.dump_history_to(stream);
  });

  if (this->is_client_connected()) {
    bus.drain_to(*this);
  }
}

void DiagServer::kick_watchdog(uint32_t extension_ms) {
  this->watchdog_deadline_ms_ = millis() + extension_ms;
}

void DiagServer::close_client(const char *reason) {
#ifdef USE_ESP32
  if (this->client_fd_ >= 0) {
    this->state_ = DiagServerState::CLOSING;
    if (reason != nullptr) {
      ESP_LOGI(TAG, "Closing diagnostic client: %s", reason);
    }
    // Graceful TCP shutdown: send FIN to notify client (curl/nc) to exit immediately
    shutdown(this->client_fd_, SHUT_RDWR);
    close(this->client_fd_);
    this->client_fd_ = -1;
    this->state_ = (this->server_fd_ >= 0) ? DiagServerState::LISTENING : DiagServerState::INACTIVE;
  }
#endif
}

void DiagServer::send(const char *msg) {
  if (msg != nullptr) {
    this->send(reinterpret_cast<const uint8_t *>(msg), strlen(msg));
  }
}

void DiagServer::send(const uint8_t *data, size_t len) {
#ifdef USE_ESP32
  if (this->client_fd_ < 0 || data == nullptr || len == 0) {
    return;
  }

  size_t sent = 0;
  uint8_t retries = 0;
  while (sent < len) {
    int res = ::send(this->client_fd_, data + sent, len - sent, MSG_DONTWAIT);
    if (res < 0) {
      if ((errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) && retries < 5) {
        // TCP TX window full during snapshot burst: yield 1ms to let LwIP drain packet
        vTaskDelay(pdMS_TO_TICKS(1));
        retries++;
        continue;
      }
      if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
        this->dropped_bytes_ += (len - sent);
        break;
      }
      this->close_client("Send failed (broken pipe / connection reset)");
      return;
    }
    sent += res;
    retries = 0;
  }
#endif
}

void DiagServer::send_line(const char *key, const char *val) {
  char line[320];
  snprintf(line, sizeof(line), " %-17s: %s\r\n", key, val);
  this->send(line);
}

}  // namespace openhvac_core
}  // namespace esphome
