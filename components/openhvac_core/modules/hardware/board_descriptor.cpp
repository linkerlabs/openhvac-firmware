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

const BoardProfile *find_board_profile(const char *model, uint8_t major, uint8_t minor, bool rs485) {
  for (size_t i = 0; i < HARDWARE_VARIANT_COUNT; i++) {
    const BoardProfile &board = HARDWARE_VARIANTS[i];
    if (board.model[0] == model[0] && board.model[1] == model[1] && board.rev.major == major &&
        board.rev.minor == minor && board.rs485 == rs485) {
      return &board;
    }
  }
  return nullptr;
}

namespace {

bool is_revision_listed(uint8_t major, uint8_t minor) {
  for (size_t i = 0; i < HARDWARE_VARIANT_COUNT; i++) {
    if (HARDWARE_VARIANTS[i].rev.major == major && HARDWARE_VARIANTS[i].rev.minor == minor) return true;
  }
  return false;
}

}  // namespace

BusVerdict evaluate_hvac_bus(const BoardDescriptor &d) {
  if (!d.is_provisioned()) return BusVerdict::NOT_PROVISIONED;
  // Two sources that disagree: neither can be trusted with the pins.
  if (d.model_conflict) return BusVerdict::MODEL_CONFLICT;
  if (d.revision_conflict) return BusVerdict::REVISION_CONFLICT;
  if (d.hw_flags_conflict) return BusVerdict::FLAGS_CONFLICT;
  // Model first: revision and flags only have a meaning within one model.
  if (d.unknown_model) return BusVerdict::UNKNOWN_MODEL;
  if (d.unknown_revision) return BusVerdict::UNKNOWN_REVISION;
  const bool rs485 = (d.hw_flags & HW_FLAG_RS485_TRANSCEIVER) != 0;
  if (d.profile == nullptr) {
    // The revision is listed, but not with this transceiver setting.
    if (d.unknown_hw_flags) return BusVerdict::UNKNOWN_HW_FLAG;
    return rs485 ? BusVerdict::RS485_NOT_SUPPORTED : BusVerdict::UNKNOWN_REVISION;
  }
  if (!d.profile->bus_supported) return BusVerdict::REVISION_NOT_SUPPORTED;
  if (d.unknown_hw_flags) return BusVerdict::UNKNOWN_HW_FLAG;
  // Defined flags that the board's table entry does not cover. The external antenna never matters.
  if (rs485 && !d.profile->rs485) return BusVerdict::RS485_NOT_SUPPORTED;
  if ((d.hw_flags & HW_FLAG_INVERTING_SHIFTER) != 0) return BusVerdict::INVERTING_SHIFTER_NOT_SUPPORTED;
  if ((d.hw_flags & HW_FLAG_OPTO_ISOLATED) != 0) return BusVerdict::OPTO_ISOLATED_NOT_SUPPORTED;
  return BusVerdict::ALLOWED;
}

const BoardProfile *hvac_pin_profile(const BoardDescriptor &d) {
  return evaluate_hvac_bus(d) == BusVerdict::ALLOWED ? d.profile : nullptr;
}

int board_led_pin(const BoardDescriptor &d) {
  return d.profile != nullptr ? d.profile->led_pin : NO_PIN;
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

  d.unknown_revision = !is_revision_listed(d.rev_major, d.rev_minor);
  d.profile = d.unknown_model ? nullptr
                              : find_board_profile(d.model, d.rev_major, d.rev_minor,
                                                   (d.hw_flags & HW_FLAG_RS485_TRANSCEIVER) != 0);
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
