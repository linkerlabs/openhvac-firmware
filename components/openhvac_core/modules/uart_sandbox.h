#pragma once

#include <cstdint>

#ifdef USE_ESP32
#include <driver/uart.h>
#include <driver/gpio.h>
#include <esp_err.h>
#endif

namespace esphome {
namespace openhvac_core {

class UartSandbox {
 public:
  static uint32_t get_blocked_param_reconfig_count();
  static uint32_t get_blocked_pin_reconfig_count();
  static uint32_t get_blocked_baud_reconfig_count();
  static uint32_t get_blocked_driver_delete_count();
  static uint32_t get_blocked_gpio_reset_count();
  static void reset_counters();

  // Pure decision predicates for host SIL unit testing & shell verification
  static bool is_console_config_permitted(int baud_rate, int parity);
  static bool is_console_pin_permitted(int tx_pin, int rx_pin);
  static bool is_console_baud_permitted(uint32_t baud_rate);
  static bool is_uart_driver_delete_permitted(int uart_num);
  static bool is_gpio_reset_permitted(int gpio_num);
};

}  // namespace openhvac_core
}  // namespace esphome
