#pragma once

#include <cstdint>
#include <string>

namespace esphome {
namespace openhvac_core {

struct BoardProfile;

struct HardwareIdentity {
  std::string board_name{"openhvac"};
  uint8_t rev_major{1};
  uint8_t rev_minor{0};
  std::string source{"Compiled Default (Fallback)"};
  uint8_t schema_version{1};
  std::string mfg_batch{"unknown"};
  std::string auth_sig{""};
  bool profile_mismatch{false};

  // Compiled defaults
  std::string compiled_name{"openhvac"};
  std::string compiled_rev{"1.0"};
  uint8_t compiled_rev_major{1};
  uint8_t compiled_rev_minor{0};

  const BoardProfile *profile_{nullptr};

  const BoardProfile *get_profile() const { return this->profile_; }
  bool is_profile_mismatch() const { return this->profile_mismatch; }

  std::string get_board_rev() const {
    return std::to_string(this->rev_major) + "." + std::to_string(this->rev_minor);
  }
  const char *get_hw_sku(const BoardProfile *hw = nullptr) const;
  bool is_hardware_signed() const {
    return !this->auth_sig.empty();
  }
  std::string get_auth_sig_short() const {
    if (this->auth_sig.length() < 16) {
      return "[None / Unverified Hardware]";
    }
    return this->auth_sig.substr(0, 8) + "... [Ed25519 Provisioned]";
  }

  void resolve();
  void set_compiled_profile(const std::string &name, const std::string &rev);
};

}  // namespace openhvac_core
}  // namespace esphome
