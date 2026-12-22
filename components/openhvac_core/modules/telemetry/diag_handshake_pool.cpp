#include "diag_handshake_pool.h"
#include <cstring>
#include <utility>
#include "../utils/timer_math.h"

namespace esphome {
namespace openhvac_core {

void DiagHandshakePool::admit(int fd, uint32_t ip, uint32_t now) {
  Slot *target = nullptr;
  for (Slot &slot : this->slots_) {
    if (slot.fd >= 0 && slot.ip == ip) {
      target = &slot;
      break;
    }
    if (slot.fd < 0 && target == nullptr) target = &slot;
  }
  if (target == nullptr) {
    target = &this->slots_[0];
    for (Slot &slot : this->slots_) {
      if (elapsed_ms(now, slot.started_ms) > elapsed_ms(now, target->started_ms)) target = &slot;
    }
  }
  this->release_(*target);
  target->fd = fd;
  target->ip = ip;
  target->started_ms = now;
}

bool DiagHandshakePool::tick(uint32_t now, DiagAuthenticated *out) {
  bool handshake_done = false;
  for (Slot &slot : this->slots_) {
    if (slot.fd < 0) continue;
    if (slot.phase == Phase::HELLO) {
      this->advance_hello_(slot, &handshake_done);
    }
    if (slot.fd >= 0 && slot.phase == Phase::CONFIRM && this->advance_confirm_(slot, out)) {
      return true;
    }
    if (slot.fd >= 0 && has_elapsed(now, slot.started_ms, TIMEOUT_MS)) {
      if (slot.phase == Phase::HELLO) {
        this->reject_(slot, diag_wire::REASON_ENCRYPTION_REQUIRED);
      } else {
        this->fail_(slot, "No confirmation");
      }
    }
  }
  return false;
}

void DiagHandshakePool::advance_hello_(Slot &slot, bool *handshake_done) {
  if (*handshake_done) return;  // one handshake per tick keeps the loop short
  using Reader = diag_wire::FrameReader<diag_wire::MAX_HANDSHAKE_PAYLOAD>;
  const Reader::Result result = slot.reader.read(
      [this, &slot](uint8_t *p, size_t n) { return this->net_->recv(slot.fd, p, n); }, diag_wire::MAX_HANDSHAKE_PAYLOAD);
  if (result == Reader::Result::PENDING) return;
  if (result == Reader::Result::CLOSED) {
    this->release_(slot);
    return;
  }
  uint8_t *payload = slot.reader.payload();
  if (result == Reader::Result::BAD || slot.reader.length() < 2 || payload[0] != diag_wire::STATUS_OK) {
    this->reject_(slot, diag_wire::REASON_ENCRYPTION_REQUIRED);
    return;
  }

  *handshake_done = true;
  slot.cipher = this->security_->create_cipher();
  if (!slot.cipher) {
    this->fail_(slot, "No memory for a session");
    return;
  }
  uint8_t *reply = slot.reply + diag_wire::HEADER_SIZE;
  size_t message_len = 0;
  const char *reason =
      slot.cipher->handshake(payload + 1, slot.reader.length() - 1, reply + 1, diag_wire::MAX_HANDSHAKE, &message_len);
  if (reason != nullptr) {
    this->reject_(slot, reason);
    return;
  }
  reply[0] = diag_wire::STATUS_OK;
  diag_wire::write_header(slot.reply, 1 + message_len);
  slot.reply_len = diag_wire::HEADER_SIZE + 1 + message_len;
  slot.reply_sent = 0;
  slot.reader.reset();
  slot.phase = Phase::CONFIRM;
}

bool DiagHandshakePool::advance_confirm_(Slot &slot, DiagAuthenticated *out) {
  while (slot.reply_sent < slot.reply_len) {
    const int n = this->net_->send(slot.fd, slot.reply + slot.reply_sent, slot.reply_len - slot.reply_sent);
    if (n < 0) {
      this->release_(slot);
      return false;
    }
    if (n == 0) return false;
    slot.reply_sent += static_cast<size_t>(n);
  }
  using Reader = diag_wire::FrameReader<diag_wire::MAX_HANDSHAKE_PAYLOAD>;
  const Reader::Result result = slot.reader.read(
      [this, &slot](uint8_t *p, size_t n) { return this->net_->recv(slot.fd, p, n); }, diag_wire::MAX_RX_PAYLOAD);
  if (result == Reader::Result::PENDING) return false;
  if (result != Reader::Result::FRAME || slot.reader.length() <= diag_wire::MAC_SIZE ||
      slot.cipher->decrypt(slot.reader.payload(), slot.reader.length()) <= 0) {
    this->fail_(slot, "Confirmation failed");
    return false;
  }
  out->fd = slot.fd;
  out->ip = slot.ip;
  out->cipher = std::move(slot.cipher);
  slot.fd = -1;  // handed over, not closed
  this->release_(slot);
  return true;
}

void DiagHandshakePool::release_(Slot &slot) {
  if (slot.fd >= 0) {
    this->net_->close(slot.fd);
    slot.fd = -1;
  }
  slot.cipher.reset();
  slot.reader.reset();
  slot.phase = Phase::HELLO;
  slot.reply_len = 0;
  slot.reply_sent = 0;
}

void DiagHandshakePool::fail_(Slot &slot, const char *reason) {
  this->failure_ = reason;
  this->failure_ip_ = slot.ip;
  this->release_(slot);
}

void DiagHandshakePool::reject_(Slot &slot, const char *reason) {
  uint8_t frame[diag_wire::HEADER_SIZE + 64];
  size_t len = std::strlen(reason);
  if (len > sizeof(frame) - diag_wire::HEADER_SIZE - 1) len = sizeof(frame) - diag_wire::HEADER_SIZE - 1;
  frame[diag_wire::HEADER_SIZE] = diag_wire::STATUS_REJECT;
  std::memcpy(frame + diag_wire::HEADER_SIZE + 1, reason, len);
  diag_wire::write_header(frame, 1 + len);
  this->net_->send(slot.fd, frame, diag_wire::HEADER_SIZE + 1 + len);  // best effort
  // Closing with unread input would reset the connection and the client could lose the reason.
  uint8_t sink[32];
  for (int i = 0; i < 4 && this->net_->recv(slot.fd, sink, sizeof(sink)) > 0; i++) {
  }
  this->fail_(slot, reason);
}

void DiagHandshakePool::clear() {
  for (Slot &slot : this->slots_) this->release_(slot);
}

const char *DiagHandshakePool::take_failure(uint32_t *ip) {
  const char *reason = this->failure_;
  if (reason != nullptr && ip != nullptr) *ip = this->failure_ip_;
  this->failure_ = nullptr;
  return reason;
}

size_t DiagHandshakePool::pending() const {
  size_t count = 0;
  for (const Slot &slot : this->slots_) count += slot.fd >= 0 ? 1 : 0;
  return count;
}

}  // namespace openhvac_core
}  // namespace esphome
