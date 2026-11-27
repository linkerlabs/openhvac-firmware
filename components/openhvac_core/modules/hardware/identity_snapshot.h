#pragma once

#include <cstdint>
#include "board_profile.h"
#include "../../openhvac_config.h"

namespace esphome {
namespace openhvac_core {

/// Plain value copy of the resolved board identity. String pointers reference HardwareIdentity-owned buffers.
struct IdentitySnapshot {
  const char *board_name{identity::CANONICAL_PROJECT_NAME};
  const char *board_rev{""};  // "MAJOR.MINOR"
  const char *newest_known_rev{""};
  const char *mfg_batch{""};
  const char *auth_sig{""};  // Signature prefix as hex, "" when absent
  const char *source_label{"unprovisioned"};
  const BoardProfile *profile{nullptr};  // Static table entry; nullptr when unprovisioned
  uint16_t crc{0};
  uint8_t rev_major{0};
  uint8_t rev_minor{0};
  uint8_t hw_variant{0};
  uint8_t hw_sku{0};
  uint8_t source{0};          // IdentitySource: 1 = eFuse, 2 = factory_data, 3 = unprovisioned
  bool has_signature{false};  // Present, NOT verified on device
  bool unknown_revision{false};
  bool rev_conflict{false};
  bool provisioned{false};
};

}  // namespace openhvac_core
}  // namespace esphome
