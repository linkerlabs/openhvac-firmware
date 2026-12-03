#include "diag_link.h"
#include <cstring>
#include <utility>

namespace esphome {
namespace openhvac_core {

bool DiagLink::listen(uint16_t port) {
  if (this->net_ == nullptr || this->listen_fd_ >= 0) return this->listen_fd_ >= 0;
  this->listen_fd_ = this->net_->listen(port);
  return this->listen_fd_ >= 0;
}

void DiagLink::shutdown() {
  this->drop_client();
  if (this->net_ == nullptr) return;
  this->pool_.clear();
  if (this->listen_fd_ >= 0) {
    this->net_->close(this->listen_fd_);
    this->listen_fd_ = -1;
  }
}

DiagLinkEvent DiagLink::tick(uint32_t now) {
  DiagLinkEvent event;
  if (this->listen_fd_ < 0) return event;

  // 1. The security rule. A session never survives a change of mode or key.
  const DiagMode mode = this->security_ != nullptr ? this->security_->mode() : DiagMode::PLAIN;
  const uint32_t key_id = mode == DiagMode::ENCRYPTED ? this->security_->key_id() : 0;
  if (mode != this->mode_ || key_id != this->key_id_) {
    this->mode_ = mode;
    this->key_id_ = key_id;
    this->pool_.clear();
    if (this->has_client()) {
      this->drop_client();
      event.closed = "Security state changed";
    }
  }

  // 2. At most one new connection per tick
  uint32_t ip = 0;
  const int fd = this->net_->accept(this->listen_fd_, &ip);
  if (fd >= 0) {
    if (mode == DiagMode::PLAIN) {
      this->adopt_(fd, ip, nullptr, &event);
    } else if (mode == DiagMode::ENCRYPTED) {
      this->pool_.admit(fd, ip, now);
    } else {
      this->net_->close(fd);
    }
  }

  // 3. Handshakes: an authenticated connection replaces the served one
  if (mode == DiagMode::ENCRYPTED) {
    DiagAuthenticated winner;
    if (this->pool_.tick(now, &winner)) {
      this->adopt_(winner.fd, winner.ip, std::move(winner.cipher), &event);
    }
    event.refused = this->pool_.take_failure(&event.refused_ip);
  }

  // 4. Finish a frame the socket did not take at once
  if (this->has_client() && this->pump_() < 0) {
    this->drop_client();
    event.closed = "Send failed (broken pipe / connection reset)";
    event.opened = false;
  }
  return event;
}

void DiagLink::adopt_(int fd, uint32_t ip, std::unique_ptr<DiagCipher> cipher, DiagLinkEvent *event) {
  if (this->has_client()) {
    this->drop_client();
    event->closed = "Superseded by new incoming connection";
  }
  this->client_fd_ = fd;
  this->client_ip_ = ip;
  this->cipher_ = std::move(cipher);
  event->opened = true;
}

int DiagLink::pump_() {
  while (this->tx_sent_ < this->tx_len_) {
    const int n = this->net_->send(this->client_fd_, this->tx_ + this->tx_sent_, this->tx_len_ - this->tx_sent_);
    if (n <= 0) return n;
    this->tx_sent_ += static_cast<size_t>(n);
  }
  this->tx_len_ = 0;
  this->tx_sent_ = 0;
  return 1;
}

int DiagLink::write(const uint8_t *data, size_t len) {
  if (!this->has_client()) return -1;
  if (len == 0) return 0;
  if (!this->cipher_) return this->net_->send(this->client_fd_, data, len);

  int state = this->pump_();
  if (state <= 0) return state;
  const size_t take = len < diag_wire::MAX_TX_PLAINTEXT ? len : diag_wire::MAX_TX_PLAINTEXT;
  uint8_t *payload = this->tx_ + diag_wire::HEADER_SIZE;
  std::memcpy(payload, data, take);
  const size_t sealed = this->cipher_->encrypt(payload, take, sizeof(this->tx_) - diag_wire::HEADER_SIZE);
  if (sealed == 0) return -1;
  diag_wire::write_header(this->tx_, sealed);
  this->tx_len_ = diag_wire::HEADER_SIZE + sealed;
  this->tx_sent_ = 0;
  state = this->pump_();
  return state < 0 ? -1 : static_cast<int>(take);
}

int DiagLink::read(uint8_t *data, size_t capacity) {
  if (!this->has_client()) return -1;
  if (!this->cipher_) return this->net_->recv(this->client_fd_, data, capacity);

  using Reader = diag_wire::FrameReader<diag_wire::MAX_RX_PAYLOAD>;
  const Reader::Result result = this->rx_.read(
      [this](uint8_t *p, size_t n) { return this->net_->recv(this->client_fd_, p, n); }, diag_wire::MAX_RX_PAYLOAD);
  if (result == Reader::Result::PENDING) return 0;
  if (result != Reader::Result::FRAME || this->rx_.length() <= diag_wire::MAC_SIZE) return -1;
  const int plain = this->cipher_->decrypt(this->rx_.payload(), this->rx_.length());
  if (plain <= 0) return -1;
  const size_t take = static_cast<size_t>(plain) < capacity ? static_cast<size_t>(plain) : capacity;
  std::memcpy(data, this->rx_.payload(), take);
  this->rx_.reset();
  return static_cast<int>(take);
}

void DiagLink::drop_client() {
  if (this->client_fd_ >= 0 && this->net_ != nullptr) {
    this->net_->close(this->client_fd_);
  }
  this->client_fd_ = -1;
  this->client_ip_ = 0;
  this->cipher_.reset();
  this->rx_.reset();
  this->tx_len_ = 0;
  this->tx_sent_ = 0;
}

}  // namespace openhvac_core
}  // namespace esphome
