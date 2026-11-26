#include "hardware_identity.h"
#include <cstdio>

namespace esphome {
namespace openhvac_core {

void HardwareIdentity::resolve() {
  this->resolve(read_identity_inputs());
}

void HardwareIdentity::resolve(const IdentityInputs &in) {
  this->desc_ = resolve_board_descriptor(in);

  const BoardProfile &newest = newest_board_profile();
  format_board_rev(newest.rev_major, newest.rev_minor, this->newest_rev_, sizeof(this->newest_rev_));

  this->board_rev_[0] = '\0';
  this->mfg_batch_[0] = '\0';
  this->auth_sig_[0] = '\0';
  if (!this->desc_.is_provisioned()) {
    return;
  }

  format_board_rev(this->desc_.rev_major, this->desc_.rev_minor, this->board_rev_, sizeof(this->board_rev_));
  format_factory_batch_string(this->desc_.mfg_year, this->desc_.mfg_week, this->mfg_batch_, sizeof(this->mfg_batch_));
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

std::string HardwareIdentity::get_auth_sig_short() const {
  if (!this->desc_.has_signature) {
    return "[No signature present]";
  }
  return std::string(this->auth_sig_) + "... [signature present, not verified on device]";
}

}  // namespace openhvac_core
}  // namespace esphome
