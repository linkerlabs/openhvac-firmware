#include "hvac_config.h"
#include "esphome/core/log.h"
#include <cstdio>
#include <cstring>

namespace esphome {
namespace openhvac_core {

static const char *const TAG = "openhvac_cfg";

bool HvacConfigManager::load(HvacProtocolConfig &cfg) {
#ifdef USE_ESP32
  nvs_handle_t handle;
  if (nvs_open(NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
    return false;
  }

  char buf[64] = {0};
  size_t len = sizeof(buf);
  if (nvs_get_str(handle, "driver", buf, &len) == ESP_OK) {
    cfg.driver = std::string(buf);
  }

  uint32_t val32 = 0;
  if (nvs_get_u32(handle, "baud", &val32) == ESP_OK && val32 > 0) {
    cfg.baud = val32;
  }

  uint8_t val8 = 0;
  if (nvs_get_u8(handle, "parity", &val8) == ESP_OK) {
    cfg.parity = val8;
  }
  if (nvs_get_u8(handle, "stop", &val8) == ESP_OK) {
    cfg.stop_bits = val8;
  }
  if (nvs_get_u8(handle, "inv_rx", &val8) == ESP_OK) {
    cfg.inv_rx = val8;
  }
  if (nvs_get_u8(handle, "inv_tx", &val8) == ESP_OK) {
    cfg.inv_tx = val8;
  }

  uint16_t val16 = 0;
  if (nvs_get_u16(handle, "poll_ms", &val16) == ESP_OK && val16 > 0) {
    cfg.poll_ms = val16;
  }

  len = sizeof(buf);
  if (nvs_get_str(handle, "slug", buf, &len) == ESP_OK) {
    cfg.slug = std::string(buf);
  }

  if (nvs_get_u32(handle, "cfg_crc", &val32) == ESP_OK) {
    cfg.cfg_crc = val32;
  }

  nvs_close(handle);
  ESP_LOGI(TAG, "Loaded HVAC config: baud=%u, parity=%u, inv_rx=%u, inv_tx=%u, slug=%s, crc=0x%08X",
           cfg.baud, cfg.parity, cfg.inv_rx, cfg.inv_tx, cfg.slug.c_str(), cfg.cfg_crc);
  return true;
#else
  return false;
#endif
}

bool HvacConfigManager::save(const HvacProtocolConfig &cfg) {
#ifdef USE_ESP32
  nvs_handle_t handle;
  if (nvs_open(NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
    ESP_LOGE(TAG, "Failed to open NVS namespace '%s' for writing", NAMESPACE);
    return false;
  }

  nvs_set_str(handle, "driver", cfg.driver.c_str());
  nvs_set_u32(handle, "baud", cfg.baud);
  nvs_set_u8(handle, "parity", cfg.parity);
  nvs_set_u8(handle, "stop", cfg.stop_bits);
  nvs_set_u8(handle, "inv_rx", cfg.inv_rx);
  nvs_set_u8(handle, "inv_tx", cfg.inv_tx);
  nvs_set_u16(handle, "poll_ms", cfg.poll_ms);
  nvs_set_str(handle, "slug", cfg.slug.c_str());
  nvs_set_u32(handle, "cfg_crc", cfg.cfg_crc);

  esp_err_t err = nvs_commit(handle);
  nvs_close(handle);

  if (err == ESP_OK) {
    ESP_LOGI(TAG, "Committed HVAC config to NVS (slug=%s, crc=0x%08X)", cfg.slug.c_str(), cfg.cfg_crc);
    return true;
  }
  ESP_LOGE(TAG, "Failed to commit HVAC config to NVS (err=%d)", err);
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

  // 5. Discard transient transition noise
  uart_flush_input(port);

  ESP_LOGI(TAG, "Applied UART hardware config: port=%d, baud=%u, parity=%d, inv_rx=%d, inv_tx=%d",
           uart_port, cfg.baud, parity, cfg.inv_rx, cfg.inv_tx);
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
  uart_flush_input(port);

  ESP_LOGI(TAG, "Flipped UART hardware inversion: port=%d, rx=%d, tx=%d", uart_port, inv_rx, inv_tx);
  return true;
#else
  return false;
#endif
}

}  // namespace openhvac_core
}  // namespace esphome
