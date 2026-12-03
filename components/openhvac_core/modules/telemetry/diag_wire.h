#pragma once
// Wire format of the encrypted diagnostic link (TCP 8888, keyed units). Definition: docs/indepth/diag_encryption_spec.md.
// ESPHome's Noise framing: 0x01 | payload length (16 bit, big-endian) | payload.

#include <cstddef>
#include <cstdint>

namespace esphome {
namespace openhvac_core {
namespace diag_wire {

constexpr uint8_t FRAME_INDICATOR = 0x01;
constexpr size_t HEADER_SIZE = 3;
constexpr size_t MAC_SIZE = 16;
constexpr uint8_t STATUS_OK = 0x00;
constexpr uint8_t STATUS_REJECT = 0x01;
constexpr size_t MAX_HANDSHAKE = 128;                       // one Noise handshake message
constexpr size_t MAX_HANDSHAKE_PAYLOAD = 1 + MAX_HANDSHAKE;  // status byte + message
constexpr size_t MAX_TX_PLAINTEXT = 1024;                   // device -> client, per frame
constexpr size_t MAX_RX_PLAINTEXT = 32;                     // client -> device, per frame
constexpr size_t MAX_RX_PAYLOAD = MAX_RX_PLAINTEXT + MAC_SIZE;
constexpr size_t TX_FRAME_SIZE = HEADER_SIZE + MAX_TX_PLAINTEXT + MAC_SIZE;

// Noise prologue: the ASCII name followed by 0x00 and the protocol version.
constexpr uint8_t PROLOGUE[] = {'O', 'p', 'e', 'n', 'H', 'V', 'A', 'C', 'D', 'i', 'a', 'g', 0x00, 0x01};

// Reason sent to a client that does not speak the protocol.
constexpr const char *REASON_ENCRYPTION_REQUIRED = "Encryption required";

inline void write_header(uint8_t *out, size_t payload_len) {
  out[0] = FRAME_INDICATOR;
  out[1] = static_cast<uint8_t>(payload_len >> 8);
  out[2] = static_cast<uint8_t>(payload_len);
}

// Reassembles one frame from a non-blocking byte source. It never reads past the frame, so it holds no surplus bytes.
template<size_t CAPACITY> class FrameReader {
 public:
  enum class Result : uint8_t { PENDING, FRAME, BAD, CLOSED };

  // recv(ptr, n): bytes read (> 0), 0 = nothing yet, < 0 = connection gone. `max_payload` <= CAPACITY.
  // After FRAME the payload stays valid until reset().
  template<typename Recv> Result read(Recv &&recv, size_t max_payload) {
    while (true) {
      const size_t want = this->have_ < HEADER_SIZE ? HEADER_SIZE : HEADER_SIZE + this->payload_len_;
      if (this->have_ >= HEADER_SIZE && this->have_ == want) {
        return Result::FRAME;
      }
      const int n = recv(this->buf_ + this->have_, want - this->have_);
      if (n == 0) return Result::PENDING;
      if (n < 0) return Result::CLOSED;
      this->have_ += static_cast<size_t>(n);
      // A wrong first byte is reported at once: a plain-text client sends less than a header.
      if (this->buf_[0] != FRAME_INDICATOR) return Result::BAD;
      if (this->have_ == HEADER_SIZE) {
        this->payload_len_ = (static_cast<size_t>(this->buf_[1]) << 8) | this->buf_[2];
        if (this->payload_len_ == 0 || this->payload_len_ > max_payload || this->payload_len_ > CAPACITY) {
          return Result::BAD;
        }
      }
    }
  }

  uint8_t *payload() { return this->buf_ + HEADER_SIZE; }
  size_t length() const { return this->payload_len_; }
  void reset() {
    this->have_ = 0;
    this->payload_len_ = 0;
  }

 private:
  uint8_t buf_[HEADER_SIZE + CAPACITY];
  size_t have_{0};
  size_t payload_len_{0};
};

}  // namespace diag_wire
}  // namespace openhvac_core
}  // namespace esphome
