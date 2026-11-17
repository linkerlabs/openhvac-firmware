#define private public
#include "modules/diag_server.h"
#undef private
#include <string>
#include <vector>

namespace openhvac_test {

static std::string g_diag_sent_text;
static std::vector<uint8_t> g_diag_sent_bytes;

void clear_diag_capture() {
  g_diag_sent_text.clear();
  g_diag_sent_bytes.clear();
}

const std::string &get_diag_sent_text() {
  return g_diag_sent_text;
}

const std::vector<uint8_t> &get_diag_sent_bytes() {
  return g_diag_sent_bytes;
}

void set_diag_client_connected(esphome::openhvac_core::DiagServer &server, bool connected) {
  server.session_.fd = connected ? 10 : -1;
  server.state_ = connected ? esphome::openhvac_core::DiagServerState::CLIENT_CONNECTED
                            : esphome::openhvac_core::DiagServerState::INACTIVE;
}

}  // namespace openhvac_test

namespace esphome {
namespace openhvac_core {

DiagServer::~DiagServer() = default;

void DiagServer::send(const char *msg) {
  if (msg != nullptr) {
    ::openhvac_test::g_diag_sent_text += msg;
  }
}

void DiagServer::send(const uint8_t *data, size_t len) {
  if (data != nullptr && len > 0) {
    ::openhvac_test::g_diag_sent_bytes.insert(::openhvac_test::g_diag_sent_bytes.end(), data, data + len);
    ::openhvac_test::g_diag_sent_text.append(reinterpret_cast<const char *>(data), len);
  }
}

void DiagServer::kick_watchdog(uint32_t now) {
  (void)now;
}

namespace system_info {
const char *get_firmware_version() {
  return "1.0.0";
}

std::string get_short_sha() {
  return "08b038e";
}

float get_internal_temp_c() {
  return 42.5f;
}
}  // namespace system_info

}  // namespace openhvac_core
}  // namespace esphome
