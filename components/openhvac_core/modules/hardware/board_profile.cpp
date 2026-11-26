#include "board_profile.h"

namespace esphome {
namespace openhvac_core {

uint16_t calculate_identity_crc16(const SiliconIdentity &id) {
  uint16_t crc = 0xFFFF;
  const uint8_t *bytes = reinterpret_cast<const uint8_t*>(&id);
  for (size_t i = 0; i < 10; i++) {
    crc ^= (static_cast<uint16_t>(bytes[i]) << 8);
    for (int b = 0; b < 8; b++) {
      if (crc & 0x8000) {
        crc = ((crc << 1) ^ 0x1021);
      } else {
        crc <<= 1;
      }
    }
  }
  return crc;
}

}  // namespace openhvac_core
}  // namespace esphome
