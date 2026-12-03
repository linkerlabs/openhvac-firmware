#pragma once
// The connections of the diagnostic server: the listener, who is served (plain or encrypted, after the security rule) and
// the byte stream to and from that one client. Callers see plaintext only. DiagServer adds the watchdog and the text.

#include <memory>
#include "diag_handshake_pool.h"
#include "diag_transport.h"
#include "diag_wire.h"

namespace esphome {
namespace openhvac_core {

// What changed during one tick(). `closed` is reported before `opened` when a new client replaces the old one.
struct DiagLinkEvent {
  const char *closed{nullptr};   // the served client was dropped: why
  bool opened{false};            // a new client is served from now on
  const char *refused{nullptr};  // a connection failed to authenticate: why
  uint32_t refused_ip{0};
};

class DiagLink {
 public:
  // `security` may be nullptr: the link then always serves plain text.
  void bind(DiagNet *net, DiagSecurity *security) {
    this->net_ = net;
    this->security_ = security;
    this->pool_.bind(net, security);
  }
  bool listen(uint16_t port);
  void shutdown();
  bool is_listening() const { return this->listen_fd_ >= 0; }

  // Applies the security state, accepts at most one connection, advances handshakes and the pending frame.
  DiagLinkEvent tick(uint32_t now);

  bool has_client() const { return this->client_fd_ >= 0; }
  bool is_encrypted() const { return this->cipher_ != nullptr; }
  uint32_t client_ip() const { return this->client_ip_; }

  // Offers plaintext. Returns the bytes taken (> 0), 0 when the client cannot take more now, < 0 when it is gone.
  // Taken bytes are never cut: an encrypted frame is completed by later calls or ticks.
  int write(const uint8_t *data, size_t len);
  // Client input as plaintext. > 0 bytes, 0 nothing, < 0 the client is gone or broke the protocol.
  int read(uint8_t *data, size_t capacity);
  void drop_client();

 private:
  void adopt_(int fd, uint32_t ip, std::unique_ptr<DiagCipher> cipher, DiagLinkEvent *event);
  int pump_();  // 1 = nothing pending, 0 = still pending, < 0 = fatal

  DiagNet *net_{nullptr};
  DiagSecurity *security_{nullptr};
  DiagMode mode_{DiagMode::CLOSED};
  uint32_t key_id_{0};
  int listen_fd_{-1};
  int client_fd_{-1};
  uint32_t client_ip_{0};
  std::unique_ptr<DiagCipher> cipher_;  // set only for an encrypted client
  DiagHandshakePool pool_;
  diag_wire::FrameReader<diag_wire::MAX_RX_PAYLOAD> rx_;
  uint8_t tx_[diag_wire::TX_FRAME_SIZE];  // the one outgoing frame
  size_t tx_len_{0};
  size_t tx_sent_{0};
};

}  // namespace openhvac_core
}  // namespace esphome
