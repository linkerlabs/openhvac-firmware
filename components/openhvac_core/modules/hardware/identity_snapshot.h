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
  const char *id_block{""};  // The 96-byte factory block as 192 lowercase hex chars, "" without a factory block
  const char *source_label{"unprovisioned"};
  const BoardProfile *profile{nullptr};  // Static table entry; nullptr when unprovisioned
  uint16_t crc{0};
  uint8_t rev_major{0};
  uint8_t rev_minor{0};
  char model[2]{};  // Product model bytes as stored, not NUL terminated; print through model_char()
  uint8_t hw_sku{0};
  uint8_t hw_flags{0};        // Flags in use (OpenHVACHardwareFlags bits 0..7)
  uint8_t source{0};          // IdentitySource: 1 = eFuse, 2 = factory_data, 3 = unprovisioned
  uint8_t key_id{0};          // Public key selector of the factory block (0 = LinkerLabs Production Root Key v1)
  bool has_signature{false};  // Present, NOT verified on device
  bool unknown_revision{false};
  bool rev_conflict{false};
  bool hw_flags_conflict{false};
  bool model_conflict{false};
  bool unknown_model{false};
  bool unknown_hw_flags{false};
  bool provisioned{false};
  BusVerdict bus_verdict{BusVerdict::NOT_PROVISIONED};
};

// Display strings of the identity (device_boot and the `identity` telemetry subpath). Pure, no allocation.
// hw_sku_name: the commercial part number of the resolved profile, "unknown" without one.
inline const char *hw_sku_name(const IdentitySnapshot &s) {
  return (s.profile != nullptr && s.profile->hw_sku != nullptr && s.profile->hw_sku[0] != '\0') ? s.profile->hw_sku
                                                                                                : "unknown";
}

// A model byte as it may be printed: letters and digits only, so that no stored byte can break a line.
inline char model_char(char c) {
  const bool safe = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
  return safe ? c : '?';
}

// identity_source_name: where the identity came from (the numeric `id_source` / `identity_source` is 1, 2, 3).
inline const char *identity_source_name(uint8_t source) {
  switch (static_cast<IdentitySource>(source)) {
    case IdentitySource::EFUSE_OTP:     return "eFuse (locked)";
    case IdentitySource::FACTORY_DATA:  return "Factory data";
    case IdentitySource::UNPROVISIONED: return "Unprovisioned";
    default:                            return "Unknown";
  }
}

}  // namespace openhvac_core
}  // namespace esphome
