#pragma once
// Connections of a keyed unit that have not proven the key yet. A connection leaves the pool as authenticated only after
// its handshake AND one valid encrypted frame: the first handshake message alone can be recorded and replayed.

#include <memory>
#include "diag_transport.h"
#include "diag_wire.h"

namespace esphome {
namespace openhvac_core {

struct DiagAuthenticated {
  int fd{-1};
  uint32_t ip{0};
  std::unique_ptr<DiagCipher> cipher;
};

class DiagHandshakePool {
 public:
  static constexpr size_t SLOTS = 2;
  static constexpr uint32_t TIMEOUT_MS = 2000;  // from accept to the confirming frame

  void bind(DiagNet *net, DiagSecurity *security) {
    this->net_ = net;
    this->security_ = security;
  }

  // Takes a new connection. One slot per source address (a new one replaces its own older one); with no slot free the
  // oldest connection is closed.
  void admit(int fd, uint32_t ip, uint32_t now);

  // Advances every slot without blocking, computing at most one handshake per call. True: `out` took an authenticated
  // connection (at most one per call).
  bool tick(uint32_t now, DiagAuthenticated *out);

  void clear();

  // The latest refusal since the previous call, or nullptr.
  const char *take_failure(uint32_t *ip);

  size_t pending() const;

 private:
  enum class Phase : uint8_t { HELLO, CONFIRM };
  struct Slot {
    int fd{-1};
    uint32_t ip{0};
    uint32_t started_ms{0};
    Phase phase{Phase::HELLO};
    std::unique_ptr<DiagCipher> cipher;
    diag_wire::FrameReader<diag_wire::MAX_HANDSHAKE_PAYLOAD> reader;
    uint8_t reply[diag_wire::HEADER_SIZE + diag_wire::MAX_HANDSHAKE_PAYLOAD];
    size_t reply_len{0};
    size_t reply_sent{0};
  };

  void advance_hello_(Slot &slot, bool *handshake_done);
  bool advance_confirm_(Slot &slot, DiagAuthenticated *out);
  void release_(Slot &slot);
  void fail_(Slot &slot, const char *reason);
  void reject_(Slot &slot, const char *reason);

  DiagNet *net_{nullptr};
  DiagSecurity *security_{nullptr};
  Slot slots_[SLOTS];
  const char *failure_{nullptr};
  uint32_t failure_ip_{0};
};

}  // namespace openhvac_core
}  // namespace esphome
