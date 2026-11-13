#pragma once

#include <cstdint>
#include <string>

#ifdef USE_ESP32
#include <driver/uart.h>
#include <nvs.h>
#include <nvs_flash.h>
#endif

namespace esphome {
namespace openhvac_core {

struct HvacProtocolConfig {
  std::string driver{"default"};
  uint32_t    baud{9600};
  uint8_t     parity{0};      // 0 = None (8N1), 1 = Even (8E1), 2 = Odd (8O1)
  uint8_t     stop_bits{1};   // 1 or 2
  uint8_t     inv_rx{0};      // 0 = Normal, 1 = Inverted
  uint8_t     inv_tx{0};      // 0 = Normal, 1 = Inverted
  uint16_t    poll_ms{1000};
  std::string slug{"default"};
  uint32_t    cfg_crc{0};
};

class HvacConfigManager {
 public:
  static constexpr const char *NAMESPACE = "hvac_cfg";

  // Loads active HVAC protocol configuration from user NVS
  static bool load(HvacProtocolConfig &cfg);

  // Commits new HVAC protocol configuration to user NVS
  static bool save(const HvacProtocolConfig &cfg);

  // Wipes "hvac_cfg" namespace to restore compiled baseline defaults
  static bool reset_defaults();

  // Applies baud, parity, stop bits, and signal inversion directly to ESP32 hardware UART
  static bool apply_uart_hardware(int uart_port, const HvacProtocolConfig &cfg);

  // Dynamically updates hardware UART line inversion and flushes RX FIFO
  static bool apply_inversion(int uart_port, bool inv_rx, bool inv_tx);
};

}  // namespace openhvac_core
}  // namespace esphome
