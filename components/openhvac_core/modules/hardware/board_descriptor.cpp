#include "board_descriptor.h"
#include "board_variants.h"
#include <cstdio>

#ifdef USE_ESP32
#include <esp_err.h>
#include <esp_efuse.h>
#endif

namespace esphome {
namespace openhvac_core {

bool is_efuse_identity_valid(const SiliconIdentity &id) {
  return id.magic == OPENHVAC_EFUSE_MAGIC && id.schema_ver == 3 &&
         calculate_identity_crc16(id) == id.crc16;
}

const BoardProfile *find_board_profile(uint8_t major, uint8_t minor) {
  const uint16_t target = static_cast<uint16_t>((static_cast<uint16_t>(major) << 8) | minor);
  for (size_t i = 0; i < HARDWARE_VARIANT_COUNT; i++) {
    if (HARDWARE_VARIANTS[i].get_rev_id() == target) {
      return &HARDWARE_VARIANTS[i];
    }
  }
  return nullptr;
}

const BoardProfile &newest_board_profile() {
  const BoardProfile *newest = &HARDWARE_VARIANTS[0];
  for (size_t i = 1; i < HARDWARE_VARIANT_COUNT; i++) {
    if (HARDWARE_VARIANTS[i].get_rev_id() > newest->get_rev_id()) {
      newest = &HARDWARE_VARIANTS[i];
    }
  }
  return *newest;
}

bool format_board_rev(uint8_t major, uint8_t minor, char *out, size_t out_len) {
  if (out == nullptr || out_len == 0) return false;
  int n = snprintf(out, out_len, "%u.%u", static_cast<unsigned>(major), static_cast<unsigned>(minor));
  return n > 0 && static_cast<size_t>(n) < out_len;
}

BoardDescriptor resolve_board_descriptor(const IdentityInputs &in) {
  BoardDescriptor d;

  const bool efuse_ok = in.efuse_valid && is_efuse_identity_valid(in.efuse);
  const bool factory_ok = in.factory_valid && is_factory_block_valid(in.factory);

  if (efuse_ok) {
    d.source = IdentitySource::EFUSE_OTP;
    d.model[0] = in.efuse.model[0];
    d.model[1] = in.efuse.model[1];
    d.rev_major = in.efuse.pcb_major;
    d.rev_minor = in.efuse.pcb_minor;
    d.hw_flags = in.efuse.hw_flags;
    if (factory_ok) d.hw_flags |= in.factory.body.hw_flags & ~HW_FLAGS_EFUSE_MASK;
    d.mfg_year = in.efuse.mfg_year;
    d.mfg_week = in.efuse.mfg_week;
    d.identity_crc = in.efuse.crc16;
    d.revision_conflict = factory_ok && (in.factory.body.pcb_major != in.efuse.pcb_major ||
                                         in.factory.body.pcb_minor != in.efuse.pcb_minor);
    d.hw_flags_conflict = factory_ok && (in.factory.body.hw_flags & HW_FLAGS_EFUSE_MASK) != in.efuse.hw_flags;
    d.model_conflict = factory_ok && (in.factory.body.sku[0] != in.efuse.model[0] ||
                                      in.factory.body.sku[1] != in.efuse.model[1]);
  } else if (factory_ok) {
    d.source = IdentitySource::FACTORY_DATA;
    d.model[0] = in.factory.body.sku[0];
    d.model[1] = in.factory.body.sku[1];
    d.rev_major = in.factory.body.pcb_major;
    d.rev_minor = in.factory.body.pcb_minor;
    d.hw_flags = in.factory.body.hw_flags;
    d.mfg_year = in.factory.body.mfg_year;
    d.mfg_week = in.factory.body.mfg_week;
  } else {
    return d;  // Unprovisioned: no profile, the caller halts
  }

  if (factory_ok) {
    d.factory_block = in.factory;
    d.has_factory_block = true;
    d.key_id = in.factory.body.key_id;
    for (size_t i = 0; i < sizeof(d.signature); i++) {
      d.signature[i] = in.factory.signature[i];
      if (d.signature[i] != 0) d.has_signature = true;
    }
  }

  d.unknown_model = !is_known_model(d.model);
  d.unknown_hw_flags = (d.hw_flags & HW_FLAGS_EFUSE_MASK & ~HW_FLAGS_DEFINED) != 0;

  const BoardProfile *exact = find_board_profile(d.rev_major, d.rev_minor);
  d.unknown_revision = (exact == nullptr);
  d.profile = exact != nullptr ? exact : &newest_board_profile();
  return d;
}

IdentityInputs read_identity_inputs() {
  IdentityInputs in;
#ifdef USE_ESP32
  // eFuse BLK3: 12 bytes (96 bits)
  in.efuse_valid = esp_efuse_read_block(EFUSE_BLK3, &in.efuse, 0, sizeof(SiliconIdentity) * 8) == ESP_OK;
  // factory_data partition (96-byte signed block)
  in.factory_valid = FactoryData::read(in.factory);
#endif
  return in;
}

}  // namespace openhvac_core
}  // namespace esphome
