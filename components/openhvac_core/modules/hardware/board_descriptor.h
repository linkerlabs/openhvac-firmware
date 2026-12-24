#pragma once

#include <cstddef>
#include <cstdint>
#include "board_profile.h"
#include "factory_data.h"

namespace esphome {
namespace openhvac_core {

// ==============================================================================
// Board Descriptor: pure identity resolution (no ESP-IDF calls, host-testable)
//
// Inputs are the raw eFuse BLK3 identity and the raw factory_data block, each with a
// "was read" flag. Validation (eFuse magic + schema + CRC16, factory block magic/version/
// range) happens inside the resolver, so a corrupt source simply counts as absent.
//
// Authority: valid eFuse wins (model, revision, date and hardware flag bits 0-7; bits 8-31 come from a valid
// factory_data block, the eFuse cannot hold them); otherwise valid factory_data (the normal production case); otherwise
// unprovisioned. Firmware never writes either source.
// Whether the board may use the HVAC bus, and with it the pins of its profile, is evaluate_hvac_bus().
// ==============================================================================

struct IdentityInputs {
  bool efuse_valid{false};    // eFuse BLK3 was read (content is validated by the resolver)
  SiliconIdentity efuse{};
  bool factory_valid{false};  // factory_data partition was read (content is validated by the resolver)
  OpenHVACFactoryBlock factory{};
};

struct BoardDescriptor {
  IdentitySource source{IdentitySource::UNPROVISIONED};
  uint8_t rev_major{0};
  uint8_t rev_minor{0};
  char model[2]{};                       // product model of the winning source; not NUL terminated
  uint8_t mfg_year{0};
  uint8_t mfg_week{0};
  uint16_t identity_crc{0};              // eFuse CRC16 when source is EFUSE_OTP, else 0
  uint32_t hw_flags{0};                  // optional populated parts, see Authority above
  uint8_t signature[FACTORY_SIG_LEN]{};  // factory_data signature bytes (all zero when absent)
  bool has_signature{false};             // any signature byte is non-zero (NOT verified on device)
  OpenHVACFactoryBlock factory_block{};  // the 96 raw bytes as stored (header + body + signature); zero without one
  bool has_factory_block{false};         // a valid factory_data block was read, whichever source won the identity
  uint8_t key_id{0};                     // factory_block body.key_id (selects the public key at the verifier); 0 without a block
  bool revision_conflict{false};         // eFuse and factory_data are both valid but disagree on revision
  bool hw_flags_conflict{false};         // eFuse and factory_data are both valid but disagree on flag bits 0-7
  bool model_conflict{false};            // eFuse and factory_data are both valid but disagree on the model
  bool unknown_model{false};             // provisioned with a model this firmware does not know
  bool unknown_hw_flags{false};          // a flag bit in 0-7 is set that this firmware does not define
  bool unknown_revision{false};          // revision is not in HARDWARE_VARIANTS
  // The board's table entry (model, revision, RS485), for reporting and the LED. nullptr when the board is not listed.
  // Bus and sense pins: hvac_pin_profile().
  const BoardProfile *profile{nullptr};

  bool is_provisioned() const { return this->source != IdentitySource::UNPROVISIONED; }
};

// Pure helpers
bool is_efuse_identity_valid(const SiliconIdentity &id);
// The board table lookup. `model` is two characters, not necessarily NUL terminated. nullptr when not listed.
const BoardProfile *find_board_profile(const char *model, uint8_t major, uint8_t minor, bool rs485);
BoardDescriptor resolve_board_descriptor(const IdentityInputs &in);

// May this board use the HVAC bus. The first reason that applies is returned.
BusVerdict evaluate_hvac_bus(const BoardDescriptor &d);
// The profile whose bus and sense pins the firmware may use: the board's own, and only when the bus is allowed. Else nullptr.
const BoardProfile *hvac_pin_profile(const BoardDescriptor &d);
// The status LED pin: the board's own, also with the bus off. NO_PIN for a board that is not listed or not provisioned.
int board_led_pin(const BoardDescriptor &d);

// Formats "MAJOR.MINOR" into out. Returns false on a short buffer.
bool format_board_rev(uint8_t major, uint8_t minor, char *out, size_t out_len);

// Thin ESP32-only reader: eFuse BLK3 and the factory_data partition. Returns empty inputs elsewhere.
IdentityInputs read_identity_inputs();

}  // namespace openhvac_core
}  // namespace esphome
