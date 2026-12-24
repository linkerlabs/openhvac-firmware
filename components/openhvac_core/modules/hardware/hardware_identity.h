#pragma once

#include <cstdint>
#include <string>
#include "board_descriptor.h"
#include "identity_snapshot.h"
#include "../../openhvac_config.h"

namespace esphome {
namespace openhvac_core {

/**
 * Single owner of the resolved board identity.
 *
 * Holds one BoardDescriptor (private) plus the strings derived from it, all filled once at
 * boot. The descriptor is produced by the pure resolve_board_descriptor(); this class only
 * adds formatting and read-only getters. Firmware never writes eFuse or factory_data.
 */
class HardwareIdentity {
 public:
  using IdentityReader = IdentityInputs (*)();
  // Reads eFuse + factory_data (ESP32 only) and resolves.
  void resolve();
  // Resolves on the first call only: whoever needs the identity first pays for the one read.
  void ensure_resolved(IdentityReader reader = &read_identity_inputs);
  // Resolves from explicit inputs (host-testable seam; resolve() calls this).
  void resolve(const IdentityInputs &in);

  // Descriptor access (read-only)
  const BoardDescriptor &descriptor() const { return this->desc_; }
  bool is_provisioned() const { return this->desc_.is_provisioned(); }
  const BoardProfile *get_profile() const { return this->desc_.profile; }  // for reporting, not for pins
  const BoardProfile *get_pin_profile() const { return hvac_pin_profile(this->desc_); }
  int get_led_pin() const { return board_led_pin(this->desc_); }
  BusVerdict get_bus_verdict() const { return evaluate_hvac_bus(this->desc_); }
  IdentitySource get_identity_source_enum() const { return this->desc_.source; }
  HwSku get_hw_sku_enum() const { return HwSku::OH; }

  uint8_t rev_major() const { return this->desc_.rev_major; }
  uint8_t rev_minor() const { return this->desc_.rev_minor; }
  uint16_t get_identity_crc() const { return this->desc_.identity_crc; }
  uint32_t get_hw_flags() const { return this->desc_.hw_flags; }

  bool is_hardware_signed() const { return this->desc_.has_signature; }  // present, NOT verified here
  bool has_revision_conflict() const { return this->desc_.revision_conflict; }
  bool has_hw_flags_conflict() const { return this->desc_.hw_flags_conflict; }
  bool is_unknown_revision() const { return this->desc_.unknown_revision; }
  bool has_model_conflict() const { return this->desc_.model_conflict; }
  bool is_unknown_model() const { return this->desc_.unknown_model; }
  bool has_unknown_hw_flags() const { return this->desc_.unknown_hw_flags; }

  // Derived strings (stable pointers into this object; valid for its lifetime)
  const char *get_board_name() const { return identity::CANONICAL_PROJECT_NAME; }
  const char *get_board_rev() const { return this->board_rev_; }          // "MAJOR.MINOR"
  const char *get_newest_known_rev() const { return this->newest_rev_; }  // newest revision in the table
  const char *get_mfg_batch() const { return this->mfg_batch_; }          // "20YY-Www" or ""
  const char *get_auth_sig() const { return this->auth_sig_; }            // first 8 signature bytes as hex, or ""
  const char *get_id_block_hex() const { return this->id_block_hex_; }    // 96-byte block as 192 hex chars, or ""
  uint8_t get_key_id() const { return this->desc_.key_id; }
  const char *get_source_label() const;                                    // "factory_data", "eFuse (locked)", ...
  std::string get_auth_sig_short() const;

  // Plain value copy for telemetry / banner consumers
  IdentitySnapshot snapshot() const;

 private:
  // Telemetry carries only a signature prefix: the full 128 hex chars would overflow the 640 B static slice.
  static constexpr size_t kAuthSigPrefixBytes = 8;

  BoardDescriptor desc_{};
  bool resolved_{false};
  char board_rev_[8]{};
  char newest_rev_[8]{};
  char mfg_batch_[16]{};
  char auth_sig_[kAuthSigPrefixBytes * 2 + 1]{};
  // The whole factory block (header + body + signature) for the `identity` stream: Home Assistant verifies it, the device never does.
  char id_block_hex_[sizeof(OpenHVACFactoryBlock) * 2 + 1]{};
};

// The one identity of this device. Three callers need it: the status LED pin (board_led_pin.h, before App.setup()), the
// UART pin gate (ESPHome sets up its UART before the core) and the core. It lives here, below all of them.
HardwareIdentity &device_identity();
// May the HVAC bus of this device be used. Resolves device_identity() if nothing has yet.
BusVerdict device_bus_verdict();

}  // namespace openhvac_core
}  // namespace esphome
