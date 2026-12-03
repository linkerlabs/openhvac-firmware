#include "diag_noise_security.h"

#include "esphome/core/defines.h"
#ifdef USE_API_NOISE
#include <new>
#include "../telemetry/diag_wire.h"
#include "esphome/components/api/api_server.h"
#include "esphome/components/noise/noise_handshake.h"
#include "esphome/core/log.h"
#endif

namespace esphome {
namespace openhvac_core {

#ifdef USE_API_NOISE
namespace {

static_assert(diag_wire::MAC_SIZE == noise::MAC_SIZE, "diagnostic frames use the Noise MAC size");
static_assert(diag_wire::MAX_HANDSHAKE >= noise::MAX_HANDSHAKE_SIZE, "a handshake message must fit a diagnostic frame");

class NoiseDiagCipher : public DiagCipher {
 public:
  explicit NoiseDiagCipher(const noise::NoiseContext &context) : context_(context) {}
  ~NoiseDiagCipher() override {
    if (this->send_ != nullptr) noise_cipherstate_free(this->send_);
    if (this->recv_ != nullptr) noise_cipherstate_free(this->recv_);
  }

  const char *handshake(uint8_t *message, size_t len, uint8_t *reply, size_t capacity, size_t *reply_len) override {
    static const char *const FAILED = "Handshake error";
    if (this->handshake_.init(this->context_, diag_wire::PROLOGUE, sizeof(diag_wire::PROLOGUE)) != 0) return FAILED;
    const int err = this->handshake_.read_message(message, len);
    if (err != 0) return LOG_STR_ARG(noise::reject_reason_for(err));  // wrong key: "Handshake MAC failure"
    if (this->handshake_.write_message(reply, capacity, *reply_len) != 0) return FAILED;
    if (this->handshake_.split(this->send_, this->recv_) != 0) return FAILED;
    return nullptr;
  }

  size_t encrypt(uint8_t *buf, size_t len, size_t capacity) override {
    NoiseBuffer buffer;
    noise_buffer_init(buffer);
    noise_buffer_set_inout(buffer, buf, len, capacity);
    return noise_cipherstate_encrypt(this->send_, &buffer) == 0 ? buffer.size : 0;
  }

  int decrypt(uint8_t *buf, size_t len) override {
    NoiseBuffer buffer;
    noise_buffer_init(buffer);
    noise_buffer_set_inout(buffer, buf, len, len);
    return noise_cipherstate_decrypt(this->recv_, &buffer) == 0 ? static_cast<int>(buffer.size) : -1;
  }

 private:
  const noise::NoiseContext &context_;
  noise::NoiseResponderHandshake handshake_;
  NoiseCipherState *send_{nullptr};
  NoiseCipherState *recv_{nullptr};
};

}  // namespace

DiagMode NoiseDiagSecurity::mode() {
  api::APIServer *server = api::global_api_server;
  if (server == nullptr || !server->is_ready()) return DiagMode::CLOSED;
  return server->get_noise_ctx().has_psk() ? DiagMode::ENCRYPTED : DiagMode::PLAIN;
}

uint32_t NoiseDiagSecurity::key_id() {
  api::APIServer *server = api::global_api_server;
  if (server == nullptr || !server->get_noise_ctx().has_psk()) return 0;
  noise::psk_t psk;
  server->get_noise_ctx().load_psk(psk);
  uint32_t hash = 2166136261u;  // FNV-1a: only used to notice that the key was replaced
  for (uint8_t b : psk) hash = (hash ^ b) * 16777619u;
  psk.fill(0);
  return hash;
}

std::unique_ptr<DiagCipher> NoiseDiagSecurity::create_cipher() {
  api::APIServer *server = api::global_api_server;
  if (server == nullptr) return nullptr;
  return std::unique_ptr<DiagCipher>(new (std::nothrow) NoiseDiagCipher(server->get_noise_ctx()));
}

#else  // a build without API encryption has no key: plain, as ever

DiagMode NoiseDiagSecurity::mode() { return DiagMode::PLAIN; }
uint32_t NoiseDiagSecurity::key_id() { return 0; }
std::unique_ptr<DiagCipher> NoiseDiagSecurity::create_cipher() { return nullptr; }

#endif

}  // namespace openhvac_core
}  // namespace esphome
