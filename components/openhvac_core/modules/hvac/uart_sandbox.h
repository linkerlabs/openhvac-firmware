// ==============================================================================
// DO NOT REMOVE / ARCHITECTURAL INVARIANT: Single-HVAC-Port Peripheral Sandbox
// ------------------------------------------------------------------------------
// PHYSICAL HARDWARE BOARD REALITY (OpenHVAC Rev 1.0):
// 1. OpenHVAC has exactly TWO physical UART instances in the entire device:
//    - UART_NUM_0: Dedicated System Console & Factory Flasher (GPIO1/GPIO3 @ 115200).
//    - UART_NUM_1: The ONE AND ONLY Designated HVAC Bus (GPIO16/GPIO17).
// 2. There is NO second or third HVAC port. There is NO other hardware UART bus.
//
// OUR INTENT & SECURITY MODEL:
// - Third-party HVAC libraries (e.g. Mitsubishi cn105, Daikin, Midea) frequently
//   contain upstream list-index bugs that mistakenly target UART_NUM_0.
// - BLUNT REJECTION (returning ESP_ERR_INVALID_ARG) IS AN ANTI-PATTERN:
//   It causes a Denial-of-Service where the library fails to reconfigure baud rates
//   (e.g. 2400 baud) or pins on its own bus, crippling AC communication recovery.
// - INTELLIGENT AUTO-REDIRECTION:
//   Because there is only ONE HVAC bus on this board, any non-console serial call
//   (baud != 115200, pins != 1/3, parity != None) can ONLY have been intended for
//   the designated HVAC port (UART_NUM_1).
// - The sandbox strictly guards UART_NUM_0 from corruption, but seamlessly
//   REMAPS rogue HVAC reconfigurations to UART_NUM_1, returning ESP_OK so the
//   HVAC driver's recovery sequence succeeds 100% on the real physical bus.
// ==============================================================================

#pragma once

#include <cstdint>

#include "../../openhvac_build_info.h"
#include "../hardware/board_profile.h"

#ifdef USE_ESP32
#include <driver/uart.h>
#include <driver/gpio.h>
#include <esp_err.h>
#endif

namespace esphome {
namespace openhvac_core {

// Hardware UART peripheral constants for OpenHVAC Rev 1.0
static constexpr int SYSTEM_CONSOLE_UART = 0;   // UART_NUM_0
static constexpr int DESIGNATED_HVAC_UART = 1;  // UART_NUM_1

// Hardware pin definitions: single source is the board YAML via build_info.h macros.
static constexpr int CONSOLE_TX_PIN = OPENHVAC_PIN_DIAG_TX;
static constexpr int CONSOLE_RX_PIN = OPENHVAC_PIN_DIAG_RX;
static constexpr int HVAC_RX_PIN = OPENHVAC_PIN_HVAC_RX;
static constexpr int HVAC_TX_PIN = OPENHVAC_PIN_HVAC_TX;

static_assert(CONSOLE_TX_PIN == 1 && CONSOLE_RX_PIN == 3, "Console TX/RX pins are frozen across PCB revisions (GPIO1/GPIO3)");
static_assert(HVAC_TX_PIN == 17 && HVAC_RX_PIN == 16, "HVAC TX/RX pins are frozen across PCB revisions (GPIO17/GPIO16)");

// What UartSandbox::set_pin() needs from outside; the ESP32 wrapper fills it, host tests inject fakes.
struct UartPinPorts {
  int (*set_pin)(int uart, int tx, int rx, int rts, int cts);  // the real uart_set_pin, returns an esp_err_t
  void (*set_line_inverse)(int uart, uint32_t mask);
  BusVerdict (*bus_verdict)();  // asked only for calls that target the HVAC UART
};

class UartSandbox {
 public:
  // The whole of the uart_set_pin wrapper. A board that may not use the bus gets no pin connected and ESP_OK (ESPHome
  // marks the UART failed on an error, and libraries retry).
  static int set_pin(const UartPinPorts &io, int uart, int tx_pin, int rx_pin, int rts_pin, int cts_pin);
  static uint32_t get_refused_pin_assignment_count();

  static uint32_t get_redirected_param_reconfig_count();
  static uint32_t get_redirected_pin_reconfig_count();
  static uint32_t get_redirected_baud_reconfig_count();
  static uint32_t get_blocked_driver_delete_count();
  static uint32_t get_blocked_gpio_reset_count();
  static void set_active_inversion_mask(uint32_t mask);
  static uint32_t get_active_inversion_mask();
  static void reset_counters();

  // Pure decision predicates for host SIL unit testing & shell verification
  static int resolve_target_uart_for_config(int requested_uart, int baud_rate, int parity);
  static int resolve_target_uart_for_pin(int requested_uart, int tx_pin, int rx_pin);
  static int resolve_target_uart_for_baud(int requested_uart, uint32_t baud_rate);
  static bool is_console_config_permitted(int baud_rate, int parity);
  static bool is_console_pin_permitted(int tx_pin, int rx_pin);
  static bool is_console_baud_permitted(uint32_t baud_rate);
  static bool is_uart_driver_delete_permitted(int uart_num);
  static bool is_gpio_reset_permitted(int gpio_num);
  static bool is_hvac_pin_assignment_valid(int tx_pin, int rx_pin);
};

}  // namespace openhvac_core
}  // namespace esphome
