#include "hvac_config.h"
#include "uart_sandbox.h"
#include "esphome/core/log.h"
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

HvacRecipeRecord serialize_recipe_record(const HvacProtocolConfig &cfg) {
  HvacRecipeRecord rec{};
  rec.magic = RECIPE_MAGIC;
  rec.recipe_ver = cfg.recipe_ver;
  rec.poll_ms = clamp_poll_interval(cfg.poll_ms, 1000);
  rec.baud = clamp_hvac_baud(cfg.baud, 9600);
  rec.flags = cfg.pack_flags();
  snprintf(rec.recipe, sizeof(rec.recipe), "%s", cfg.recipe.c_str());
  return rec;
}

bool deserialize_recipe_record(const HvacRecipeRecord &rec, size_t record_len, HvacProtocolConfig &cfg) {
  if (record_len < 12 || rec.magic != RECIPE_MAGIC) {
    return false;
  }

  char bounded_name[MAX_RECIPE_NAME_LEN];
  std::memcpy(bounded_name, rec.recipe, sizeof(bounded_name));
  bounded_name[MAX_RECIPE_NAME_LEN - 1] = '\0';
  cfg.set_recipe_name(bounded_name);

  cfg.recipe_ver = rec.recipe_ver;
  cfg.baud = clamp_hvac_baud(rec.baud, 9600);
  cfg.poll_ms = clamp_poll_interval(rec.poll_ms, 1000);

  cfg.unpack_flags(rec.flags);
  if (cfg.parity > 2) {
    cfg.parity = 0;
  }
  if (cfg.stop_bits != 1 && cfg.stop_bits != 2) {
    cfg.stop_bits = 1;
  }
  return true;
}

bool HvacConfigManager::load(HvacProtocolConfig &cfg) {
#ifdef USE_ESP32
  nvs_handle_t handle;
  if (nvs_open(NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
    return false;
  }

  // Defensive length query to handle downgrade/upgrade across versions
  size_t stored_size = 0;
  esp_err_t err = nvs_get_blob(handle, KEY_RECIPE, nullptr, &stored_size);
  if (err != ESP_OK || stored_size == 0) {
    nvs_close(handle);
    return false;
  }

  HvacRecipeRecord rec{};
  size_t read_size = std::min(stored_size, sizeof(rec));
  err = nvs_get_blob(handle, KEY_RECIPE, &rec, &read_size);
  nvs_close(handle);

  if (!deserialize_recipe_record(rec, read_size, cfg)) {
    ESP_LOGW(TAG, "NVS recipe record validation failed (magic=0x%02X, size=%zu), using defaults",
             (unsigned)rec.magic, read_size);
    return false;
  }

  ESP_LOGI(TAG, "Loaded atomic HVAC recipe: '%s' (v%u) | baud=%u, parity=%u, stop=%u, inv_rx=%u, inv_tx=%u, poll=%ums",
           cfg.recipe.c_str(), (unsigned) cfg.recipe_ver, (unsigned) cfg.baud, (unsigned) cfg.parity, (unsigned) cfg.stop_bits,
           (unsigned) cfg.inv_rx, (unsigned) cfg.inv_tx, (unsigned) cfg.poll_ms);
  return true;
#else
  return false;
#endif
}

bool HvacConfigManager::save(const HvacProtocolConfig &cfg) {
#ifdef USE_ESP32
  HvacRecipeRecord rec = serialize_recipe_record(cfg);

  nvs_handle_t handle;
  if (nvs_open(NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
    ESP_LOGE(TAG, "Failed to open NVS namespace '%s' for writing", NAMESPACE);
    return false;
  }

  // Single atomic write transaction (32 bytes = 1 NVS flash entry slot)
  esp_err_t err = nvs_set_blob(handle, KEY_RECIPE, &rec, sizeof(rec));
  if (err == ESP_OK) {
    err = nvs_commit(handle);
  }
  nvs_close(handle);

  if (err == ESP_OK) {
    ESP_LOGI(TAG, "Committed atomic HVAC recipe to NVS: '%s' (v%u, baud=%u, flags=0x%08X)",
             rec.recipe, (unsigned) rec.recipe_ver, (unsigned) rec.baud, (unsigned) rec.flags);
    return true;
  }
  ESP_LOGE(TAG, "Failed to commit atomic HVAC recipe to NVS (err=%d)", err);
  return false;
#else
  return false;
#endif
}

bool HvacConfigManager::reset_defaults() {
#ifdef USE_ESP32
  nvs_handle_t handle;
  if (nvs_open(NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
    return false;
  }
  nvs_erase_all(handle);
  nvs_commit(handle);
  nvs_close(handle);
  UartSandbox::set_active_inversion_mask(0);
  ESP_LOGW(TAG, "Erased '%s' NVS namespace - restored baseline defaults", NAMESPACE);
  return true;
#else
  return false;
#endif
}

bool HvacConfigManager::apply_uart_hardware(int uart_port, const HvacProtocolConfig &cfg) {
#ifdef USE_ESP32
  if (uart_port < 0 || uart_port >= UART_NUM_MAX) {
    return false;
  }
  auto port = static_cast<uart_port_t>(uart_port);

  // 1. Configure dynamic baud rate
  if (cfg.baud >= 1200 && cfg.baud <= 115200) {
    uart_set_baudrate(port, cfg.baud);
  }

  // 2. Configure parity
  uart_parity_t parity = UART_PARITY_DISABLE;
  if (cfg.parity == 1) parity = UART_PARITY_EVEN;
  else if (cfg.parity == 2) parity = UART_PARITY_ODD;
  uart_set_parity(port, parity);

  // 3. Configure stop bits
  uart_stop_bits_t stop = (cfg.stop_bits == 2) ? UART_STOP_BITS_2 : UART_STOP_BITS_1;
  uart_set_stop_bits(port, stop);

  // 4. Configure signal inversion
  uint32_t inv_mask = 0;
  if (cfg.inv_rx) inv_mask |= UART_SIGNAL_RXD_INV;
  if (cfg.inv_tx) inv_mask |= UART_SIGNAL_TXD_INV;
  uart_set_line_inverse(port, inv_mask);
  UartSandbox::set_active_inversion_mask(inv_mask);

  // 5. Discard transient transition noise
  uart_flush_input(port);

  ESP_LOGI(TAG, "Applied UART hardware config: port=%d, baud=%u, parity=%d, inv_rx=%d, inv_tx=%d",
           uart_port, (unsigned) cfg.baud, parity, cfg.inv_rx, cfg.inv_tx);
  return true;
#else
  return false;
#endif
}

bool HvacConfigManager::apply_inversion(int uart_port, bool inv_rx, bool inv_tx) {
#ifdef USE_ESP32
  if (uart_port < 0 || uart_port >= UART_NUM_MAX) {
    return false;
  }
  auto port = static_cast<uart_port_t>(uart_port);

  uint32_t inv_mask = 0;
  if (inv_rx) inv_mask |= UART_SIGNAL_RXD_INV;
  if (inv_tx) inv_mask |= UART_SIGNAL_TXD_INV;

  uart_set_line_inverse(port, inv_mask);
  UartSandbox::set_active_inversion_mask(inv_mask);
  uart_flush_input(port);

  ESP_LOGI(TAG, "Applied UART hardware inversion: port=%d, rx=%d, tx=%d", uart_port, inv_rx, inv_tx);
  return true;
#else
  return false;
#endif
}

}  // namespace openhvac_core
}  // namespace esphome
