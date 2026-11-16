#pragma once

#include <cstdint>
#include <string>

namespace esphome {
namespace openhvac_core {

struct BoardProfile;

enum class HalSyncState : uint8_t {
  SYNCED_EFUSE_AND_NVS  = 0,
  HEALED_NVS_FROM_EFUSE = 1,
  FALLBACK_NVS_ONLY     = 2,
  UNPROVISIONED_ERROR   = 3
};

struct CompiledProfileFallback {
  std::string name{"openhvac"};
  std::string rev{"1.0"};
  uint8_t rev_major{1};
  uint8_t rev_minor{0};
};

struct HardwareIdentity {
  std::string board_name{"openhvac"};
  uint8_t rev_major{1};
  uint8_t rev_minor{0};
  std::string source{"Compiled Default (Fallback)"};
  uint8_t schema_version{1};
  std::string mfg_batch{"unknown"};
  std::string auth_sig{""};
  bool profile_mismatch{false};
  uint8_t hw_variant{0};
  uint16_t identity_crc{0};
  HalSyncState hal_state{HalSyncState::FALLBACK_NVS_ONLY};

  // Compiled fallback profile
  CompiledProfileFallback compiled{};

  const BoardProfile *profile_{nullptr};

  const BoardProfile *get_profile() const { return this->profile_; }
  bool is_profile_mismatch() const { return this->profile_mismatch; }
  HalSyncState get_hal_sync_state() const { return this->hal_state; }
  uint8_t get_hw_variant() const { return this->hw_variant; }
  uint16_t get_identity_crc() const { return this->identity_crc; }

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
