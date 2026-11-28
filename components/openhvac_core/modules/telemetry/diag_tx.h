#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace esphome {
namespace openhvac_core {
namespace diag_tx {

// Connect-time text (banner) is written as many tiny pieces (one send per art line, per "\r\n", per key/value).
// With TCP_NODELAY every piece becomes its own LwIP segment, and LwIP caps the number of unacknowledged
// segments (TCP_SND_QUEUELEN, ~16 by default). The cap is hit after the ASCII art, send() returns EAGAIN while
// the send buffer still has room, and the bounded retry gave up -> the lines in between were dropped.
// The fix is to coalesce connect-time text into a few large writes (this batch) and spend a small, total stall budget.
constexpr size_t BATCH_CAPACITY = 1024;    // member buffer of DiagServer (not on any stack)
constexpr uint8_t STALL_BUDGET_TICKS = 6;  // total 1-tick (10 ms) waits per reliable window: <= ~60 ms

// Fixed-size byte accumulator.
class Batch {
 public:
  size_t append(const uint8_t *data, size_t len) {
    const size_t room = BATCH_CAPACITY - this->len_;
    const size_t n = len < room ? len : room;
    if (n > 0) {
      std::memcpy(this->buf_ + this->len_, data, n);
      this->len_ += n;
    }
    return n;
  }
  bool full() const { return this->len_ >= BATCH_CAPACITY; }
  bool empty() const { return this->len_ == 0; }
  size_t size() const { return this->len_; }
  const uint8_t *data() const { return this->buf_; }
  void clear() { this->len_ = 0; }

 private:
  uint8_t buf_[BATCH_CAPACITY];
  size_t len_{0};
};

// Writes as much of [data, data+len) as the socket takes. send_fn(ptr, n) returns bytes accepted (> 0),
// 0 = would block (EAGAIN/EWOULDBLOCK/EINTR), < 0 = fatal. On would-block, wait_fn() yields one tick and
// *stall_budget is decremented; with an empty budget the rest is left unsent. Partial sends just continue.
template <typename SendFn, typename WaitFn>
size_t send_all(SendFn &&send_fn, WaitFn &&wait_fn, const uint8_t *data, size_t len, uint8_t *stall_budget,
                bool *fatal) {
  size_t sent = 0;
  while (sent < len) {
    const int res = send_fn(data + sent, len - sent);
    if (res < 0) {
      *fatal = true;
      break;
    }
    if (res == 0) {
      if (*stall_budget == 0) {
        break;
      }
      (*stall_budget)--;
      wait_fn();
      continue;
    }
    sent += static_cast<size_t>(res);
  }
  return sent;
}

}  // namespace diag_tx
}  // namespace openhvac_core
}  // namespace esphome
