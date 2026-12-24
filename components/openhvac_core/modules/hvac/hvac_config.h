#pragma once

#include <cstdint>
#include <cstddef>
#include <string>

#ifdef USE_ESP32
#include <driver/uart.h>
#include <nvs.h>
#include <nvs_flash.h>
#endif

namespace esphome {
namespace openhvac_core {

// ---------------------------------------------------------------------------
// Layered HVAC recipes.
// The brand's compiled UART profile is the immutable base. The NVS record stores only an
// override mask + values; effective profile = base with each overridden field replaced.
// ---------------------------------------------------------------------------
static constexpr uint8_t  RECIPE_MAGIC        = 0x52u; // 'R' for Recipe
static constexpr uint8_t  CURRENT_RECIPE_VER  = 2u;
static constexpr size_t   MAX_RECIPE_NAME_LEN = 20u;   // 19 characters + null terminator

// NVS `flags` layout (v2):
// [0]     inv_rx      [1] inv_tx      [2..3] parity (0 None, 1 Even, 2 Odd)      [4] 2 stop bits
// [5..7]  reserved (flow control / RS-485)
// [8..12] override bits: baud, parity, stop_bits, inv_rx, inv_tx
// [13..23] reserved
// [24..31] CRC-8 of the brand slug the record was saved under
static constexpr uint32_t HVAC_FLAG_INV_RX      = (1u << 0);
static constexpr uint32_t HVAC_FLAG_INV_TX      = (1u << 1);
static constexpr uint32_t HVAC_FLAG_PARITY_MASK = (3u << 2);
static constexpr uint32_t HVAC_FLAG_STOP_BITS   = (1u << 4);
static constexpr uint32_t HVAC_FLAG_OVR_SHIFT   = 8u;
static constexpr uint32_t HVAC_FLAG_OVR_MASK    = (0x1Fu << HVAC_FLAG_OVR_SHIFT);
static constexpr uint32_t HVAC_FLAG_BRAND_SHIFT = 24u;
static constexpr uint32_t HVAC_FLAG_BRAND_MASK  = (0xFFu << HVAC_FLAG_BRAND_SHIFT);

// Override mask as sent by Home Assistant (`apply_hvac_recipe.overrides`).
static constexpr uint8_t RECIPE_OVR_BAUD        = (1u << 0);
static constexpr uint8_t RECIPE_OVR_PARITY      = (1u << 1);
static constexpr uint8_t RECIPE_OVR_STOP_BITS   = (1u << 2);
static constexpr uint8_t RECIPE_OVR_INV_RX      = (1u << 3);
static constexpr uint8_t RECIPE_OVR_INV_TX      = (1u << 4);
static constexpr uint8_t RECIPE_OVR_FORMAT_MASK = 0x07u;  // baud | parity | stop_bits (UART_FORMAT)
static constexpr uint8_t RECIPE_OVR_ALL         = 0x1Fu;

// Capability bits reported as `recipe_caps`.
static constexpr uint8_t RECIPE_CAP_LAYERED     = (1u << 0);
static constexpr uint8_t RECIPE_CAP_UART_FORMAT = (1u << 1);  // not supported yet

// 32-Byte Atomic NVS Record (fits into exactly 1 NVS flash entry slot)
struct __attribute__((packed)) HvacRecipeRecord {
  uint8_t  magic;                              // 0x52 ('R')
  uint8_t  recipe_ver;                         // Record version (2)
  uint16_t poll_ms;                            // Kept for compatibility, not part of the recipe contract
  uint32_t baud;                               // Overridden baud (base baud when not overridden)
  uint32_t flags;                              // See layout above
  char     recipe[MAX_RECIPE_NAME_LEN];        // Recipe id (19 chars + NUL)
};
static_assert(sizeof(HvacRecipeRecord) == 32, "HvacRecipeRecord must be exactly 32 bytes for 1 NVS slot");

// Effective (or base) UART line profile.
struct HvacProtocolConfig {
  uint32_t baud{9600};
  uint8_t  parity{0};      // 0 = None, 1 = Even, 2 = Odd
  uint8_t  stop_bits{1};   // 1 or 2
  uint8_t  inv_rx{0};
  uint8_t  inv_tx{0};
  uint16_t poll_ms{1000};  // Stored in the record only; not part of the HA contract

  uint32_t pack_flags() const {
    uint32_t f = 0;
    if (this->inv_rx != 0) f |= HVAC_FLAG_INV_RX;
    if (this->inv_tx != 0) f |= HVAC_FLAG_INV_TX;
    f |= (static_cast<uint32_t>(this->parity) & 0x03u) << 2;
    if (this->stop_bits == 2) f |= HVAC_FLAG_STOP_BITS;
    return f;
  }

  void unpack_flags(uint32_t f) {
    this->inv_rx = (f & HVAC_FLAG_INV_RX) ? 1 : 0;
    this->inv_tx = (f & HVAC_FLAG_INV_TX) ? 1 : 0;
    this->parity = static_cast<uint8_t>((f >> 2) & 0x03u);
    if (this->parity > 2) {
      this->parity = 0;
    }
    this->stop_bits = (f & HVAC_FLAG_STOP_BITS) ? 2 : 1;
  }

  bool operator==(const HvacProtocolConfig &o) const {
    return baud == o.baud && parity == o.parity && stop_bits == o.stop_bits &&
           inv_rx == o.inv_rx && inv_tx == o.inv_tx;
  }
};

// Decoded recipe override: id + HA-layout mask + the values for the overridden fields.
struct HvacRecipeOverride {
  std::string        recipe;       // "" when none
  uint8_t            mask{0};      // HA layout: bit0 baud .. bit4 inv_tx
  HvacProtocolConfig values{};     // Only fields whose mask bit is set are meaningful
};

// Pure validation, merge and serialization helpers (host-testable, no NVS)
bool is_valid_hvac_baud(uint32_t baud);
uint32_t clamp_hvac_baud(uint32_t baud, uint32_t fallback = 9600);
uint16_t clamp_poll_interval(uint16_t poll_ms, uint16_t fallback = 1000);
uint8_t hvac_crc8(const char *s);
uint8_t hvac_brand_tag(const std::string &brand);

// Returns nullptr when the request is acceptable, otherwise a short reason string.
const char *validate_recipe_request(const std::string &recipe, uint8_t overrides_ha_mask);

// Effective profile = base with each overridden field replaced.
HvacProtocolConfig merge_recipe(const HvacProtocolConfig &base, const HvacRecipeOverride &ovr);

HvacRecipeRecord serialize_recipe_record(const HvacRecipeOverride &ovr, const HvacProtocolConfig &base,
                                         uint8_t brand_tag);

// The CRC-8 brand tag the record was saved under (bits 24..31 of `flags`).
inline uint8_t recipe_record_brand_tag(const HvacRecipeRecord &rec) {
  return static_cast<uint8_t>(rec.flags >> HVAC_FLAG_BRAND_SHIFT);
}

// Returns true when the record yields an active override for `brand_tag`.
// Wrong size, bad magic/version, brand mismatch, or no effective override => false and `out` untouched.
bool deserialize_recipe_record(const HvacRecipeRecord &rec, size_t record_len, uint8_t brand_tag,
                               HvacRecipeOverride &out);

// True when a stored record can never apply to `brand_tag` (wrong size, magic, version or brand tag): safe to erase.
bool recipe_record_is_foreign(const HvacRecipeRecord &rec, size_t record_len, uint8_t brand_tag);

// Storage seam so the persistence flow is testable on the host.
class HvacRecipeStore {
 public:
  virtual ~HvacRecipeStore() = default;
  virtual bool read(HvacRecipeRecord &rec, size_t &len) = 0;
  virtual bool write(const HvacRecipeRecord &rec) = 0;
  virtual bool erase() = 0;
};

class HvacConfigManager {
 public:
  static constexpr const char *NAMESPACE  = "hvac_cfg";
  static constexpr const char *KEY_RECIPE = "recipe";

  // NVS-backed store (namespace "hvac_cfg", key "recipe"); no-op on host builds.
  static HvacRecipeStore &nvs_store();

  // Applies baud, parity and stop bits to the ESP32 hardware UART and hands the unit's line settings to UartSandbox,
  // which sets the inversion.
  static bool apply_uart_hardware(int uart_port, const HvacProtocolConfig &cfg);
};

}  // namespace openhvac_core
}  // namespace esphome
