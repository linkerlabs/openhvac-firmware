#include "hardware_identity.h"
#include "board_variants.h"
#include <cstdio>

namespace esphome {
namespace openhvac_core {

void HardwareIdentity::resolve() {
  this->resolve(read_identity_inputs());
}

void HardwareIdentity::ensure_resolved(IdentityReader reader) {
  if (!this->resolved_) {
    this->resolve(reader());
  }
}

HardwareIdentity &device_identity() {
  static HardwareIdentity identity;
  return identity;
}

BusVerdict device_bus_verdict() {
  device_identity().ensure_resolved();
  return device_identity().get_bus_verdict();
}

void HardwareIdentity::resolve(const IdentityInputs &in) {
  this->desc_ = resolve_board_descriptor(in);
  this->resolved_ = true;

  // Reported in `profile_mismatch` only; its pins are never borrowed.
  uint16_t newest = 0;
  for (size_t i = 0; i < HARDWARE_VARIANT_COUNT; i++) {
    if (HARDWARE_VARIANTS[i].get_rev_id() > newest) newest = HARDWARE_VARIANTS[i].get_rev_id();
  }
  format_board_rev(static_cast<uint8_t>(newest >> 8), static_cast<uint8_t>(newest & 0xFF), this->newest_rev_,
                   sizeof(this->newest_rev_));

  this->board_rev_[0] = '\0';
  this->mfg_batch_[0] = '\0';
  this->auth_sig_[0] = '\0';
  this->id_block_hex_[0] = '\0';
  if (!this->desc_.is_provisioned()) {
    return;
  }

  format_board_rev(this->desc_.rev_major, this->desc_.rev_minor, this->board_rev_, sizeof(this->board_rev_));
  format_factory_batch_string(this->desc_.mfg_year, this->desc_.mfg_week, this->mfg_batch_, sizeof(this->mfg_batch_));
  if (this->desc_.has_factory_block) {
    format_factory_signature_hex(reinterpret_cast<const uint8_t *>(&this->desc_.factory_block),
                                 sizeof(this->desc_.factory_block), this->id_block_hex_, sizeof(this->id_block_hex_));
  }
  if (this->desc_.has_signature) {
    format_factory_signature_hex(this->desc_.signature, kAuthSigPrefixBytes,
                                 this->auth_sig_, sizeof(this->auth_sig_));
  }
}

const char *HardwareIdentity::get_source_label() const {
  switch (this->desc_.source) {
    case IdentitySource::EFUSE_OTP:     return "eFuse (locked)";
    case IdentitySource::FACTORY_DATA:  return "factory_data";
    default:                            return "unprovisioned";
  }
}

IdentitySnapshot HardwareIdentity::snapshot() const {
  IdentitySnapshot s;
  s.board_name = this->get_board_name();
  s.board_rev = this->board_rev_;
  s.newest_known_rev = this->newest_rev_;
  s.mfg_batch = this->mfg_batch_;
  s.auth_sig = this->auth_sig_;
  s.id_block = this->id_block_hex_;
  s.key_id = this->get_key_id();
  s.source_label = this->get_source_label();
  s.profile = this->get_profile();
  s.bus_verdict = this->get_bus_verdict();
  s.crc = this->get_identity_crc();
  s.rev_major = this->rev_major();
  s.rev_minor = this->rev_minor();
  s.model[0] = this->desc_.model[0];
  s.model[1] = this->desc_.model[1];
  s.hw_sku = static_cast<uint8_t>(this->get_hw_sku_enum());
  s.source = static_cast<uint8_t>(this->get_identity_source_enum());
  s.has_signature = this->is_hardware_signed();
  s.unknown_revision = this->is_unknown_revision();
  s.rev_conflict = this->has_revision_conflict();
  s.hw_flags = static_cast<uint8_t>(this->get_hw_flags());
  s.hw_flags_conflict = this->has_hw_flags_conflict();
  s.model_conflict = this->has_model_conflict();
  s.unknown_model = this->is_unknown_model();
  s.unknown_hw_flags = this->has_unknown_hw_flags();
  s.provisioned = this->is_provisioned();
  return s;
}

std::string HardwareIdentity::get_auth_sig_short() const {
  if (!this->desc_.has_signature) {
    return "[No signature present]";
  }
  return std::string(this->auth_sig_) + "... [signature present, not verified on device]";
}

}  // namespace openhvac_core
}  // namespace esphome
