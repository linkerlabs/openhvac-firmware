#include "hvac_config.h"
#include "uart_sandbox.h"
#include "esphome/core/log.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace esphome {
namespace openhvac_core {

static const char *const TAG = "openhvac_cfg";

bool is_valid_hvac_baud(uint32_t baud) {
  return baud == 1200 || baud == 2400 || baud == 4800 || baud == 9600 ||
         baud == 19200 || baud == 38400 || baud == 57600 || baud == 115200;
}

uint32_t clamp_hvac_baud(uint32_t baud, uint32_t fallback) {
  return is_valid_hvac_baud(baud) ? baud : fallback;
}

uint16_t clamp_poll_interval(uint16_t poll_ms, uint16_t fallback) {
  return (poll_ms >= 50 && poll_ms <= 60000) ? poll_ms : fallback;
}

uint8_t hvac_crc8(const char *s) {
  uint8_t crc = 0;
  for (; s != nullptr && *s != '\0'; ++s) {
    crc ^= static_cast<uint8_t>(*s);
    for (int i = 0; i < 8; i++) {
      crc = (crc & 0x80u) ? static_cast<uint8_t>((crc << 1) ^ 0x07u) : static_cast<uint8_t>(crc << 1);
    }
  }
  return crc;
}

uint8_t hvac_brand_tag(const std::string &brand) {
  return hvac_crc8(brand.c_str());
}

const char *validate_recipe_request(const std::string &recipe, uint8_t overrides_ha_mask) {
  if (recipe.empty()) return "empty recipe id";
  if (recipe.length() >= MAX_RECIPE_NAME_LEN) return "recipe id longer than 19 chars";
  if (overrides_ha_mask == 0) return "no overrides";
  if ((overrides_ha_mask & ~RECIPE_OVR_ALL) != 0) return "unknown override bits";
  if ((overrides_ha_mask & RECIPE_OVR_FORMAT_MASK) != 0) return "UART format overrides not supported";
  return nullptr;
}

HvacProtocolConfig merge_recipe(const HvacProtocolConfig &base, const HvacRecipeOverride &ovr) {
  HvacProtocolConfig eff = base;
  if (ovr.mask & RECIPE_OVR_BAUD) eff.baud = ovr.values.baud;
  if (ovr.mask & RECIPE_OVR_PARITY) eff.parity = ovr.values.parity;
  if (ovr.mask & RECIPE_OVR_STOP_BITS) eff.stop_bits = ovr.values.stop_bits;
  if (ovr.mask & RECIPE_OVR_INV_RX) eff.inv_rx = ovr.values.inv_rx ? 1 : 0;
  if (ovr.mask & RECIPE_OVR_INV_TX) eff.inv_tx = ovr.values.inv_tx ? 1 : 0;
  return eff;
}

HvacRecipeRecord serialize_recipe_record(const HvacRecipeOverride &ovr, const HvacProtocolConfig &base,
                                         uint8_t brand_tag) {
  // Non-overridden fields carry the base values so the record is deterministic.
  HvacProtocolConfig vals = merge_recipe(base, ovr);
  HvacRecipeRecord rec{};
  rec.magic = RECIPE_MAGIC;
  rec.recipe_ver = CURRENT_RECIPE_VER;
  rec.poll_ms = clamp_poll_interval(vals.poll_ms, 1000);
  rec.baud = clamp_hvac_baud(vals.baud, 9600);
  rec.flags = vals.pack_flags() |
              ((static_cast<uint32_t>(ovr.mask & RECIPE_OVR_ALL) << HVAC_FLAG_OVR_SHIFT) & HVAC_FLAG_OVR_MASK) |
              (static_cast<uint32_t>(brand_tag) << HVAC_FLAG_BRAND_SHIFT);
  snprintf(rec.recipe, sizeof(rec.recipe), "%s", ovr.recipe.c_str());
  return rec;
}

bool deserialize_recipe_record(const HvacRecipeRecord &rec, size_t record_len, uint8_t brand_tag,
                               HvacRecipeOverride &out) {
  if (record_len != sizeof(HvacRecipeRecord) || rec.magic != RECIPE_MAGIC || rec.recipe_ver != CURRENT_RECIPE_VER) {
    return false;
  }
  if (recipe_record_brand_tag(rec) != brand_tag) {
    return false;  // A recipe must never leak across a brand switch
  }

  HvacRecipeOverride tmp;
  tmp.values.unpack_flags(rec.flags);
  tmp.values.baud = clamp_hvac_baud(rec.baud, 9600);
  tmp.values.poll_ms = clamp_poll_interval(rec.poll_ms, 1000);
  // Format overrides (unsupported for now) are ignored; only inversion is honoured.
  tmp.mask = static_cast<uint8_t>(static_cast<uint8_t>((rec.flags >> HVAC_FLAG_OVR_SHIFT) & RECIPE_OVR_ALL) &
                                  static_cast<uint8_t>(~RECIPE_OVR_FORMAT_MASK));
  if (tmp.mask == 0) {
    return false;
  }

  char bounded_name[MAX_RECIPE_NAME_LEN];
  std::memcpy(bounded_name, rec.recipe, sizeof(bounded_name));
  bounded_name[MAX_RECIPE_NAME_LEN - 1] = '\0';
  tmp.recipe = bounded_name;
  out = tmp;
  return true;
}

bool recipe_record_is_foreign(const HvacRecipeRecord &rec, size_t record_len, uint8_t brand_tag) {
  // Anything that deserialize_recipe_record() could never apply to this brand because of its identity (size, magic,
  // version, brand tag) is foreign. A record of this brand with no effective override is not foreign: it is just inert.
  return record_len != sizeof(HvacRecipeRecord) || rec.magic != RECIPE_MAGIC || rec.recipe_ver != CURRENT_RECIPE_VER ||
         recipe_record_brand_tag(rec) != brand_tag;
}

namespace {

class NvsRecipeStore : public HvacRecipeStore {
 public:
  bool read(HvacRecipeRecord &rec, size_t &len) override {
#ifdef USE_ESP32
    nvs_handle_t handle;
    if (nvs_open(HvacConfigManager::NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
      return false;
    }
    size_t stored_size = 0;
    esp_err_t err = nvs_get_blob(handle, HvacConfigManager::KEY_RECIPE, nullptr, &stored_size);
    if (err != ESP_OK || stored_size == 0) {
      nvs_close(handle);
      return false;
    }
    rec = HvacRecipeRecord{};
    len = std::min(stored_size, sizeof(rec));
    err = nvs_get_blob(handle, HvacConfigManager::KEY_RECIPE, &rec, &len);
    nvs_close(handle);
    return err == ESP_OK;
#else
    (void) rec;
    (void) len;
    return false;
#endif
  }

  bool write(const HvacRecipeRecord &rec) override {
#ifdef USE_ESP32
    nvs_handle_t handle;
    if (nvs_open(HvacConfigManager::NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
      ESP_LOGE(TAG, "Failed to open NVS namespace '%s' for writing", HvacConfigManager::NAMESPACE);
      return false;
    }
    esp_err_t err = nvs_set_blob(handle, HvacConfigManager::KEY_RECIPE, &rec, sizeof(rec));
    if (err == ESP_OK) {
      err = nvs_commit(handle);
    }
    nvs_close(handle);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Failed to commit HVAC recipe to NVS (err=%d)", err);
    }
    return err == ESP_OK;
#else
    (void) rec;
    return false;
#endif
  }

  bool erase() override {
#ifdef USE_ESP32
    nvs_handle_t handle;
    if (nvs_open(HvacConfigManager::NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
      return false;
    }
    nvs_erase_all(handle);
    nvs_commit(handle);
    nvs_close(handle);
    ESP_LOGW(TAG, "Erased '%s' NVS namespace", HvacConfigManager::NAMESPACE);
    return true;
#else
    return false;
#endif
  }
};

}  // namespace

HvacRecipeStore &HvacConfigManager::nvs_store() {
  static NvsRecipeStore store;
  return store;
}

bool HvacConfigManager::apply_uart_hardware(int uart_port, const HvacProtocolConfig &cfg) {
#ifdef USE_ESP32
  if (uart_port < 0 || uart_port >= UART_NUM_MAX) {
    return false;
  }
  auto port = static_cast<uart_port_t>(uart_port);

  if (cfg.baud >= 1200 && cfg.baud <= 115200) {
    uart_set_baudrate(port, cfg.baud);
  }

  uart_parity_t parity = UART_PARITY_DISABLE;
  if (cfg.parity == 1) parity = UART_PARITY_EVEN;
  else if (cfg.parity == 2) parity = UART_PARITY_ODD;
  uart_set_parity(port, parity);

  uart_stop_bits_t stop = (cfg.stop_bits == 2) ? UART_STOP_BITS_2 : UART_STOP_BITS_1;
  uart_set_stop_bits(port, stop);

  // Effective inversion; the same mask is re-applied by UartSandbox after driver re-inits.
  uint32_t inv_mask = 0;
  if (cfg.inv_rx) inv_mask |= UART_SIGNAL_RXD_INV;
  if (cfg.inv_tx) inv_mask |= UART_SIGNAL_TXD_INV;
  uart_set_line_inverse(port, inv_mask);
  UartSandbox::set_active_inversion_mask(inv_mask);

  uart_flush_input(port);

  ESP_LOGI(TAG, "Applied UART hardware config: port=%d, baud=%u, parity=%d, stop=%u, inv_rx=%d, inv_tx=%d",
           uart_port, (unsigned) cfg.baud, parity, (unsigned) cfg.stop_bits, cfg.inv_rx, cfg.inv_tx);
  return true;
#else
  (void) uart_port;
  (void) cfg;
  return false;
#endif
}

}  // namespace openhvac_core
}  // namespace esphome
