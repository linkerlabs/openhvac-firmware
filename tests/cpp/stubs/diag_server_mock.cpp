#include <memory>
#define private public
#include "modules/telemetry/diag_server.h"
#undef private
#include "diag_server_mock.h"
#include <algorithm>
#include <limits>
#include <string>
#include <vector>

namespace openhvac_test {

static std::string g_diag_sent_text;
static std::vector<uint8_t> g_diag_sent_bytes;
static size_t g_diag_reliable_bytes = 0;
static size_t g_diag_watchdog_kicks = 0;
static size_t g_chunk_max_accept = std::numeric_limits<size_t>::max();
static bool g_chunk_fatal = false;

void clear_diag_capture() {
  g_diag_sent_text.clear();
  g_diag_sent_bytes.clear();
  g_diag_reliable_bytes = 0;
  g_diag_watchdog_kicks = 0;
  g_chunk_max_accept = std::numeric_limits<size_t>::max();
  g_chunk_fatal = false;
}

size_t get_diag_reliable_bytes() {
  return g_diag_reliable_bytes;
}

size_t get_diag_watchdog_kicks() {
  return g_diag_watchdog_kicks;
}

void set_diag_chunk_behavior(size_t max_accept_per_call, bool fatal) {
  g_chunk_max_accept = max_accept_per_call;
  g_chunk_fatal = fatal;
}

const std::string &get_diag_sent_text() {
  return g_diag_sent_text;
}

const std::vector<uint8_t> &get_diag_sent_bytes() {
  return g_diag_sent_bytes;
}

void set_diag_client_connected(esphome::openhvac_core::DiagServer &server, bool connected) {
  server.link_.client_fd_ = connected ? 10 : -1;
  server.state_ = connected ? esphome::openhvac_core::DiagServerState::CLIENT_CONNECTED
                            : esphome::openhvac_core::DiagServerState::INACTIVE;
}

}  // namespace openhvac_test

namespace esphome {
namespace openhvac_core {

DiagServer::~DiagServer() = default;

void DiagServer::send(const char *msg) {
  if (msg != nullptr) {
    this->send(reinterpret_cast<const uint8_t *>(msg), std::char_traits<char>::length(msg));
  }
}

void DiagServer::send(const uint8_t *data, size_t len) {
  if (data != nullptr && len > 0) {
    ::openhvac_test::g_diag_sent_bytes.insert(::openhvac_test::g_diag_sent_bytes.end(), data, data + len);
    ::openhvac_test::g_diag_sent_text.append(reinterpret_cast<const char *>(data), len);
    if (this->reliable_send_) {
      ::openhvac_test::g_diag_reliable_bytes += len;
    }
  }
}

// The mock captures every byte immediately; there is no batch to flush
void DiagServer::flush_pending() {}

int DiagServer::raw_send_(const uint8_t *data, size_t len) {
  (void) data;
  return static_cast<int>(len);
}

int DiagServer::send_chunk_nonblocking(const uint8_t *data, size_t len) {
  if (data == nullptr || len == 0) {
    return 0;
  }
  if (::openhvac_test::g_chunk_fatal) {
    this->link_.client_fd_ = -1;
    this->state_ = DiagServerState::LISTENING;
    return -1;
  }
  const size_t accepted = std::min(len, ::openhvac_test::g_chunk_max_accept);
  if (accepted > 0) {
    ::openhvac_test::g_diag_sent_bytes.insert(::openhvac_test::g_diag_sent_bytes.end(), data, data + accepted);
    ::openhvac_test::g_diag_sent_text.append(reinterpret_cast<const char *>(data), accepted);
  }
  return static_cast<int>(accepted);
}

void DiagServer::send_line(const char *key, const char *val) {
  char line[320];
  snprintf(line, sizeof(line), " %-17s: %s\r\n", key, val);
  this->send(line);
}

void DiagServer::kick_watchdog(uint32_t now) {
  (void)now;
  ::openhvac_test::g_diag_watchdog_kicks++;
}

}  // namespace openhvac_core
}  // namespace esphome
