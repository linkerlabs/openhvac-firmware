#include "board_profile.h"
#include "board_variants.h"
#include "factory_data.h"

#ifdef USE_ESP32
#include <esp_err.h>
#include <esp_efuse.h>
#include <nvs_flash.h>
#include <nvs.h>
#endif

namespace esphome {
namespace openhvac_core {

uint16_t calculate_identity_crc16(const SiliconIdentity &id) {
  uint16_t crc = 0xFFFF;
  const uint8_t *bytes = reinterpret_cast<const uint8_t*>(&id);
  for (size_t i = 0; i < 10; i++) {
    crc ^= (static_cast<uint16_t>(bytes[i]) << 8);
    for (int b = 0; b < 8; b++) {
      if (crc & 0x8000) {
        crc = ((crc << 1) ^ 0x1021);
      } else {
        crc <<= 1;
      }
    }
  }
  return crc;
}

SiliconIdentity& BoardResolver::get_identity() {
  static SiliconIdentity identity{};
  return identity;
}

const char*& BoardResolver::get_source() {
  static const char *source = "Compiled Default (Fallback)";
  return source;
}

IdentitySource BoardResolver::get_source_enum() {
  if (is_unprovisioned()) return IdentitySource::UNPROVISIONED;
  if (is_bench_mode()) return IdentitySource::BENCH_PROTOTYPE;
  return IdentitySource::EFUSE_OTP;
}

bool& BoardResolver::is_unprovisioned() {
  static bool unprovisioned = false;
  return unprovisioned;
}

bool& BoardResolver::is_bench_mode() {
  static bool bench_mode = false;
  return bench_mode;
}

bool& BoardResolver::is_auto_healed() {
  static bool auto_healed = false;
  return auto_healed;
}

bool& BoardResolver::is_future_revision() {
  static bool future_revision = false;
  return future_revision;
}

const BoardProfile& BoardResolver::find_variant(uint8_t major, uint8_t minor, bool &out_future) {
  uint16_t target_id = (static_cast<uint16_t>(major) << 8) | minor;
  for (size_t i = 0; i < HARDWARE_VARIANT_COUNT; i++) {
    if (HARDWARE_VARIANTS[i].get_rev_id() == target_id) {
      out_future = false;
      return HARDWARE_VARIANTS[i];
    }
  }
  out_future = true;
  return HARDWARE_VARIANTS[HARDWARE_VARIANT_COUNT - 1];
}

void BoardResolver::force_variant(uint8_t index) {
  if (index < HARDWARE_VARIANT_COUNT) {
    auto &profile = const_cast<BoardProfile&>(get());
    profile = HARDWARE_VARIANTS[index];
  }
}

const BoardProfile& BoardResolver::get() {
  static BoardProfile active_profile;
  static bool resolved = false;

  if (resolved) {
    return active_profile;
  }

  bool efuse_valid = false;
  bool factory_data_valid = false;
  SiliconIdentity efuse_id{};
  SiliconIdentity factory_data_id{};

#ifdef USE_ESP32
  // 1. Read Silicon OTP eFuse (12 Bytes / 96 bits from EFUSE_BLK3)
  if (esp_efuse_read_block(EFUSE_BLK3, &efuse_id, 0, sizeof(SiliconIdentity) * 8) == ESP_OK) {
    if (efuse_id.magic == OPENHVAC_EFUSE_MAGIC && efuse_id.schema_ver == 1) {
      if (calculate_identity_crc16(efuse_id) == efuse_id.crc16) {
        efuse_valid = true;
      }
    }
  }

  // 2. Read Factory Data partition (0x3FF000 C-Struct)
  factory_data_valid = FactoryData::read_identity(factory_data_id);
#endif

  // 3. Authority Resolution
  uint8_t target_major = 1;
  uint8_t target_minor = 0;

  if (efuse_valid) {
    get_identity() = efuse_id;
    get_source() = "eFuse OTP (Locked)";
    target_major = efuse_id.pcb_major;
    target_minor = efuse_id.pcb_minor;
    is_bench_mode() = false;
    is_unprovisioned() = false;
  } else if (factory_data_valid) {
    // Bench Prototype Mode: eFuse is unburned, but valid Factory Data sector was flashed
    get_identity() = factory_data_id;
    get_source() = "BENCH PROTOTYPE (eFuse Unburned | Using Factory Data Sector)";
    target_major = factory_data_id.pcb_major;
    target_minor = factory_data_id.pcb_minor;
    is_bench_mode() = true;
    is_unprovisioned() = false;
  } else {
    // Neither eFuse nor Factory Data is provisioned: Unprovisioned silicon
    is_unprovisioned() = true;
    is_bench_mode() = false;
    get_source() = "UNPROVISIONED SILICON (Halted)";
    get_identity().magic = 0;
    get_identity().pcb_major = 0;
    get_identity().pcb_minor = 0;
    get_identity().hw_variant = 0;
    get_identity().mfg_year = 0;
    get_identity().mfg_week = 0;
    get_identity().schema_ver = 0;
    get_identity().crc16 = 0;
    target_major = 1;
    target_minor = 0;
  }

  // 4. Packed 16-bit Rainbow Table lookup
  bool future = false;
  active_profile = find_variant(target_major, target_minor, future);
  is_future_revision() = future;

  resolved = true;
  return active_profile;
}

}  // namespace openhvac_core
}  // namespace esphome
