#include "hardware_identity.h"
#include "../board_profile.h"
#include "boot_diagnostics.h"
#include "esphome/core/log.h"
#include <cstdio>
#include <cctype>

namespace esphome {
namespace openhvac_core {

static const char *const TAG = "openhvac.id";

const char *HardwareIdentity::get_hw_sku(const BoardProfile *hw) const {
  if (hw != nullptr) return hw->hw_sku;
  return this->profile_ != nullptr ? this->profile_->hw_sku : "OH-ESP32-R10";
}

void HardwareIdentity::resolve() {
#ifdef USE_ESP32
  // 1. Resolve active hardware profile from immutable Rainbow Table & Silicon Resolver
  this->profile_ = &BoardResolver::get();
  this->source = BoardResolver::get_source();

  // If silicon is completely unprovisioned, return immediately to let setup() stall safely
  if (BoardResolver::is_unprovisioned()) {
    return;
  }

  this->rev_major = this->profile_->rev_major;
  this->rev_minor = this->profile_->rev_minor;

  const auto &id = BoardResolver::get_identity();
  char bbuf[16];
  snprintf(bbuf, sizeof(bbuf), "20%02u-W%02u", id.mfg_year, id.mfg_week);
  this->mfg_batch = std::string(bbuf);
  this->schema_version = id.schema_ver;

  // 2. Read hardware metadata & auth signature via FactoryData abstraction
  uint32_t hw_flags = 0;
  FactoryData::read_calibration(
      this->board_name,
      this->mfg_batch,
      this->auth_sig,
      hw_flags
  );

  // 3. Evaluate true universal hardware compatibility
  if (BoardResolver::is_future_revision()) {
    this->profile_mismatch = true;
    ESP_LOGW(TAG, "Hardware revision (%u.%u) is newer than firmware Rainbow Table. Update firmware!",
             this->rev_major, this->rev_minor);
  } else {
    this->profile_mismatch = false;
  }

  // 4. Record hardware identity attributes into boot diagnostics
  g_boot_diag.pcb_major = this->rev_major;
  g_boot_diag.pcb_minor = this->rev_minor;
  g_boot_diag.hw_variant = id.hw_variant;
  g_boot_diag.identity_crc = id.crc16;
  if (BoardResolver::is_auto_healed()) {
    g_boot_diag.hal_state = HalSyncState::HEALED_NVS_FROM_EFUSE;
  } else if (BoardResolver::is_bench_mode()) {
    g_boot_diag.hal_state = HalSyncState::FALLBACK_NVS_ONLY;
  } else {
    g_boot_diag.hal_state = HalSyncState::SYNCED_EFUSE_AND_NVS;
  }
#endif
}

void HardwareIdentity::set_compiled_profile(const std::string &name, const std::string &rev) {
  this->compiled_name = name;
  this->compiled_rev = rev;
  this->board_name = name;

  int maj = 1, min = 0;
  const char *p = rev.c_str();
  while (*p && !isdigit(static_cast<unsigned char>(*p))) p++;
  if (*p && sscanf(p, "%d.%d", &maj, &min) >= 1) {
    this->compiled_rev_major = static_cast<uint8_t>(maj);
    this->compiled_rev_minor = static_cast<uint8_t>(min);
    this->rev_major = static_cast<uint8_t>(maj);
    this->rev_minor = static_cast<uint8_t>(min);
  }
}

}  // namespace openhvac_core
}  // namespace esphome
