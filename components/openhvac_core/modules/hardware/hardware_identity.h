#pragma once

#include <cstdint>
#include <string>
#include "board_profile.h"

#if __has_include("../../build_info.h")
#include "../../build_info.h"
#elif __has_include("build_info.h")
#include "build_info.h"
#elif __has_include("../../linter_defaults.h")
#include "../../linter_defaults.h"
#elif __has_include("linter_defaults.h")
#include "linter_defaults.h"
#endif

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
#if defined(OPENHVAC_BOARD_NAME)
  std::string name{OPENHVAC_BOARD_NAME};
#else
  std::string name{"openhvac"};
#endif
#if defined(OPENHVAC_BOARD_REV)
  std::string rev{OPENHVAC_BOARD_REV};
#else
  std::string rev{"1.0"};
#endif
  uint8_t rev_major{1};
  uint8_t rev_minor{0};
};

struct HardwareIdentity {
#if defined(OPENHVAC_BOARD_NAME)
  std::string board_name{OPENHVAC_BOARD_NAME};
#else
  std::string board_name{"openhvac"};
#endif
  uint8_t rev_major{1};
  uint8_t rev_minor{0};
#if defined(OPENHVAC_BOARD_REV)
  std::string board_rev{OPENHVAC_BOARD_REV};
#else
  std::string board_rev{"1.0"};
#endif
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

  const std::string &get_board_rev() const { return this->board_rev; }
  const char *get_board_rev_c_str() const { return this->board_rev.c_str(); }
  const char *get_hw_sku(const BoardProfile *hw = nullptr) const;
  HwSku get_hw_sku_enum() const { return HwSku::OH; }
  IdentitySource get_identity_source_enum() const { return BoardResolver::get_source_enum(); }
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
