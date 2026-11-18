#include "uart_sandbox.h"
#include <cstdio>

namespace esphome {
namespace openhvac_core {

static uint32_t s_blocked_param_reconfigs = 0;
static uint32_t s_blocked_pin_reconfigs = 0;
static uint32_t s_blocked_baud_reconfigs = 0;
static uint32_t s_blocked_driver_deletes = 0;
static uint32_t s_blocked_gpio_resets = 0;

uint32_t UartSandbox::get_blocked_param_reconfig_count() {
  return s_blocked_param_reconfigs;
}

uint32_t UartSandbox::get_blocked_pin_reconfig_count() {
  return s_blocked_pin_reconfigs;
}

uint32_t UartSandbox::get_blocked_baud_reconfig_count() {
  return s_blocked_baud_reconfigs;
}

uint32_t UartSandbox::get_blocked_driver_delete_count() {
  return s_blocked_driver_deletes;
}

uint32_t UartSandbox::get_blocked_gpio_reset_count() {
  return s_blocked_gpio_resets;
}

void UartSandbox::reset_counters() {
  s_blocked_param_reconfigs = 0;
  s_blocked_pin_reconfigs = 0;
  s_blocked_baud_reconfigs = 0;
  s_blocked_driver_deletes = 0;
  s_blocked_gpio_resets = 0;
}

bool UartSandbox::is_console_config_permitted(int baud_rate, int parity) {
  // Console invariant: 115200 baud, Parity Disabled (8N1)
  return (baud_rate == 115200 && parity == 0);
}

bool UartSandbox::is_console_pin_permitted(int tx_pin, int rx_pin) {
  // Console invariant: GPIO1 (TX) and GPIO3 (RX) or -1 (UART_PIN_NO_CHANGE)
  const bool tx_ok = (tx_pin == 1 || tx_pin == -1);
  const bool rx_ok = (rx_pin == 3 || rx_pin == -1);
  return (tx_ok && rx_ok);
}

bool UartSandbox::is_console_baud_permitted(uint32_t baud_rate) {
  // Console invariant: 115200 baud
  return (baud_rate == 115200);
}

bool UartSandbox::is_uart_driver_delete_permitted(int uart_num) {
  // Console driver (UART0) must never be deleted at runtime; designated HVAC UARTs are permitted
  return (uart_num != 0);
}

bool UartSandbox::is_gpio_reset_permitted(int gpio_num) {
  // Protect core system silicon: Console (1, 3), Status LED / Strapping (2), and Buck ADC (33).
  // Designated HVAC bus pins (GPIO 16, 17) and all other pins are 100% permitted.
  if (gpio_num == 1 || gpio_num == 3 || gpio_num == 2 || gpio_num == 33) {
    return false;
  }
  return true;
}

}  // namespace openhvac_core
}  // namespace esphome

#ifdef USE_ESP32

extern "C" {

// Real ESP-IDF implementations provided by libdriver.a
extern esp_err_t __real_uart_param_config(uart_port_t uart_num, const uart_config_t *uart_config);
extern esp_err_t __real_uart_set_pin(uart_port_t uart_num, int tx_io_num, int rx_io_num, int rts_io_num, int cts_io_num);
extern esp_err_t __real_uart_set_baudrate(uart_port_t uart_num, uint32_t baud_rate);
extern esp_err_t __real_uart_driver_delete(uart_port_t uart_num);
extern esp_err_t __real_gpio_reset_pin(gpio_num_t gpio_num);

/**
 * @brief GNU ld wrapper for uart_param_config.
 * Protects UART_NUM_0 (System Console); 100% unrestricted on designated HVAC UARTs.
 */
esp_err_t __wrap_uart_param_config(uart_port_t uart_num, const uart_config_t *uart_config) {
  if (uart_num == UART_NUM_0) {
    if (uart_config != nullptr) {
      if (!esphome::openhvac_core::UartSandbox::is_console_config_permitted(
              uart_config->baud_rate, static_cast<int>(uart_config->parity))) {
        esphome::openhvac_core::s_blocked_param_reconfigs++;
        fputs("[OPENHVAC SANDBOX] Blocked rogue third-party attempt to reconfigure console UART0!\n", stdout);
        fflush(stdout);
        return ESP_ERR_INVALID_ARG;
      }
    }
  }
  return __real_uart_param_config(uart_num, uart_config);
}

/**
 * @brief GNU ld wrapper for uart_set_pin.
 * Prevents stealing GPIO 1 (TX) and GPIO 3 (RX) away from UART_NUM_0; 100% unrestricted on designated HVAC UARTs.
 */
esp_err_t __wrap_uart_set_pin(uart_port_t uart_num, int tx_io_num, int rx_io_num, int rts_io_num, int cts_io_num) {
  if (uart_num == UART_NUM_0) {
    if (!esphome::openhvac_core::UartSandbox::is_console_pin_permitted(tx_io_num, rx_io_num)) {
      esphome::openhvac_core::s_blocked_pin_reconfigs++;
      fputs("[OPENHVAC SANDBOX] Blocked rogue attempt to re-route UART0 pins away from GPIO1/3!\n", stdout);
      fflush(stdout);
      return ESP_ERR_INVALID_ARG;
    }
  }
  return __real_uart_set_pin(uart_num, tx_io_num, rx_io_num, rts_io_num, cts_io_num);
}

/**
 * @brief GNU ld wrapper for uart_set_baudrate.
 * Prevents shifting UART_NUM_0 away from 115200 baud; 100% unrestricted on designated HVAC UARTs.
 */
esp_err_t __wrap_uart_set_baudrate(uart_port_t uart_num, uint32_t baud_rate) {
  if (uart_num == UART_NUM_0) {
    if (!esphome::openhvac_core::UartSandbox::is_console_baud_permitted(baud_rate)) {
      esphome::openhvac_core::s_blocked_baud_reconfigs++;
      fputs("[OPENHVAC SANDBOX] Blocked rogue attempt to alter UART0 baud rate!\n", stdout);
      fflush(stdout);
      return ESP_ERR_INVALID_ARG;
    }
  }
  return __real_uart_set_baudrate(uart_num, baud_rate);
}

/**
 * @brief GNU ld wrapper for uart_driver_delete.
 * Prevents tearing down the UART_NUM_0 console driver; 100% unrestricted on designated HVAC UARTs.
 */
esp_err_t __wrap_uart_driver_delete(uart_port_t uart_num) {
  if (uart_num == UART_NUM_0) {
    esphome::openhvac_core::s_blocked_driver_deletes++;
    fputs("[OPENHVAC SANDBOX] Blocked rogue attempt to delete console UART0 driver!\n", stdout);
    fflush(stdout);
    return ESP_ERR_INVALID_ARG;
  }
  return __real_uart_driver_delete(uart_num);
}

/**
 * @brief GNU ld wrapper for gpio_reset_pin.
 * Protects critical system silicon pins (GPIO 1, 3, 2, 33); 100% unrestricted on designated HVAC bus pins (GPIO 16, 17).
 */
esp_err_t __wrap_gpio_reset_pin(gpio_num_t gpio_num) {
  if (!esphome::openhvac_core::UartSandbox::is_gpio_reset_permitted(static_cast<int>(gpio_num))) {
    esphome::openhvac_core::s_blocked_gpio_resets++;
    fputs("[OPENHVAC SANDBOX] Blocked unauthorized reset of protected system GPIO!\n", stdout);
    fflush(stdout);
    return ESP_ERR_INVALID_ARG;
  }
  return __real_gpio_reset_pin(gpio_num);
}

}  // extern "C"

#endif  // USE_ESP32
