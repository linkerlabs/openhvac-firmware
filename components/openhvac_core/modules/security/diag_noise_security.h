#pragma once
// The security rule of the diagnostic port, the same as the OTA lock's: nobody is served until the API server has loaded its
// saved key, plain text without a key, Noise with Home Assistant's API key once there is one. Uses ESPHome's own Noise
// handshake and the API server's key context; no key copy is kept.

#include "../telemetry/diag_transport.h"

namespace esphome {
namespace openhvac_core {

class NoiseDiagSecurity : public DiagSecurity {
 public:
  DiagMode mode() override;
  uint32_t key_id() override;
  std::unique_ptr<DiagCipher> create_cipher() override;
};

}  // namespace openhvac_core
}  // namespace esphome
