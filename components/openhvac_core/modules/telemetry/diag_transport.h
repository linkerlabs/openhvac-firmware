#pragma once
// What the diagnostic link needs from the outside: sockets (diag_net_lwip.h) and the security rule with its cipher
// (modules/security/diag_noise_security.h). Host tests provide fakes.

#include <cstddef>
#include <cstdint>
#include <memory>

namespace esphome {
namespace openhvac_core {

// Non-blocking TCP.
class DiagNet {
 public:
  virtual ~DiagNet() = default;
  virtual int listen(uint16_t port) = 0;                           // listening descriptor, < 0 on failure
  virtual int accept(int listen_fd, uint32_t *ip) = 0;             // descriptor, < 0 when none is waiting
  virtual int recv(int fd, uint8_t *data, size_t len) = 0;         // > 0 bytes, 0 nothing yet, < 0 closed or failed
  virtual int send(int fd, const uint8_t *data, size_t len) = 0;   // > 0 bytes taken, 0 would block, < 0 fatal
  virtual void close(int fd) = 0;
};

// The encryption of one connection.
class DiagCipher {
 public:
  virtual ~DiagCipher() = default;
  // Takes handshake message 1 (consumed in place) and writes message 2. nullptr on success, else the reject reason.
  virtual const char *handshake(uint8_t *message, size_t len, uint8_t *reply, size_t capacity, size_t *reply_len) = 0;
  // In place; `len` plaintext bytes become the returned number of ciphertext bytes (0 = failed).
  virtual size_t encrypt(uint8_t *buf, size_t len, size_t capacity) = 0;
  // In place; returns the plaintext length, < 0 when the frame does not authenticate.
  virtual int decrypt(uint8_t *buf, size_t len) = 0;
};

enum class DiagMode : uint8_t {
  CLOSED,     // the saved key is not known yet: nobody is served
  PLAIN,      // no key
  ENCRYPTED,  // key set: authenticated clients only
};

class DiagSecurity {
 public:
  virtual ~DiagSecurity() = default;
  virtual DiagMode mode() = 0;
  // Changes when the key changes; 0 without a key. A fingerprint, not the key.
  virtual uint32_t key_id() = 0;
  virtual std::unique_ptr<DiagCipher> create_cipher() = 0;
};

}  // namespace openhvac_core
}  // namespace esphome
