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

#include "uart_sandbox.h"
#include <cstdio>
#include <cinttypes>

namespace esphome {
namespace openhvac_core {

static uint32_t s_redirected_param_reconfigs = 0;
static uint32_t s_redirected_pin_reconfigs = 0;
static uint32_t s_redirected_baud_reconfigs = 0;
static uint32_t s_blocked_driver_deletes = 0;
static uint32_t s_blocked_gpio_resets = 0;
static LineSettings s_line_settings{};
static uint32_t s_ignored_inversions = 0;
static uint32_t s_refused_pin_assignments = 0;

uint32_t UartSandbox::get_redirected_param_reconfig_count() {
  return s_redirected_param_reconfigs;
}

uint32_t UartSandbox::get_redirected_pin_reconfig_count() {
  return s_redirected_pin_reconfigs;
}

uint32_t UartSandbox::get_redirected_baud_reconfig_count() {
  return s_redirected_baud_reconfigs;
}

uint32_t UartSandbox::get_blocked_driver_delete_count() {
  return s_blocked_driver_deletes;
}

uint32_t UartSandbox::get_blocked_gpio_reset_count() {
  return s_blocked_gpio_resets;
}

uint32_t UartSandbox::get_planned_inversion_mask(const UartPinPorts &io) {
  const BoardProfile *board = io.pin_profile();
  if (board == nullptr) {
    return 0;
  }
  const BusPlan plan = plan_bus(*board, s_line_settings);
  return uart_inversion_mask(plan.rx_inverted, plan.tx_inverted);
}

void UartSandbox::apply_line_settings(const UartPinPorts &io, const LineSettings &brand) {
  s_line_settings = brand;
  // Also with mask 0: a reset recipe has to clear the inversion of the one before it.
  io.set_line_inverse(DESIGNATED_HVAC_UART, get_planned_inversion_mask(io));
}

uint32_t UartSandbox::resolve_line_inversion(int uart, uint32_t requested, uint32_t planned) {
  return uart == DESIGNATED_HVAC_UART ? planned : requested;
}

uint32_t UartSandbox::filter_line_inversion(const UartPinPorts &io, int uart, uint32_t requested) {
  if (uart != DESIGNATED_HVAC_UART) {
    return requested;  // the console and any other port: untouched, and the identity is not read for them
  }
  const uint32_t mask = resolve_line_inversion(uart, requested, get_planned_inversion_mask(io));
  if (requested != 0 && requested != mask && s_ignored_inversions++ == 0) {
    char buf[128];
    snprintf(buf, sizeof(buf),
             "[OPENHVAC SANDBOX] Ignored UART inversion 0x%02" PRIx32 ": board and brand need 0x%02" PRIx32 "\n",
             requested, mask);
    fputs(buf, stdout);
    fflush(stdout);
  }
  return mask;
}

uint32_t UartSandbox::get_ignored_inversion_count() {
  return s_ignored_inversions;
}

void UartSandbox::reset_counters() {
  s_redirected_param_reconfigs = 0;
  s_redirected_pin_reconfigs = 0;
  s_redirected_baud_reconfigs = 0;
  s_blocked_driver_deletes = 0;
  s_blocked_gpio_resets = 0;
  s_line_settings = LineSettings{};
  s_ignored_inversions = 0;
  s_refused_pin_assignments = 0;
}

uint32_t UartSandbox::get_refused_pin_assignment_count() {
  return s_refused_pin_assignments;
}

int UartSandbox::set_pin(const UartPinPorts &io, int uart, int tx_pin, int rx_pin, int rts_pin, int cts_pin) {
  constexpr int kOk = 0;              // ESP_OK
  constexpr int kInvalidArg = 0x102;  // ESP_ERR_INVALID_ARG
  const int target = resolve_target_uart_for_pin(uart, tx_pin, rx_pin);
  if (target == SYSTEM_CONSOLE_UART) {
    return io.set_pin(uart, tx_pin, rx_pin, rts_pin, cts_pin);
  }

  // The bus gate. It comes first: on a refused board nothing may connect a signal to any pin through this UART.
  const BusVerdict verdict = io.bus_verdict();
  if (verdict != BusVerdict::ALLOWED) {
    if (s_refused_pin_assignments++ == 0) {
      char buf[128];
      snprintf(buf, sizeof(buf), "[OPENHVAC SANDBOX] HVAC bus off (%s): UART pins not connected\n",
               bus_verdict_text(verdict));
      fputs(buf, stdout);
      fflush(stdout);
    }
    return kOk;
  }

  int tx = tx_pin;
  int rx = rx_pin;
  if (target != uart) {
    s_redirected_pin_reconfigs++;
    char buf[160];
    snprintf(buf, sizeof(buf),
             "[OPENHVAC SANDBOX] Auto-redirected rogue pin reconfig from UART0 -> HVAC UART%d (tx=%d, rx=%d)\n",
             target, tx_pin, rx_pin);
    fputs(buf, stdout);
    fflush(stdout);
    // Map requested pins: ensure the HVAC bus uses physical GPIO17 (TX) and GPIO16 (RX)
    tx = (tx_pin == HVAC_TX_PIN || tx_pin == 1) ? HVAC_TX_PIN : tx_pin;
    rx = (rx_pin == HVAC_RX_PIN || rx_pin == 2 || rx_pin == 3) ? HVAC_RX_PIN : rx_pin;
  } else if (!is_hvac_pin_assignment_valid(tx_pin, rx_pin)) {
    // Ensure HVAC UART never borrows protected system pins (1, 3, 2, 33)
    fputs("[OPENHVAC SANDBOX] Blocked attempt to assign protected system pins to HVAC UART!\n", stdout);
    fflush(stdout);
    return kInvalidArg;
  }

  const int res = io.set_pin(target, tx, rx, rts_pin, cts_pin);
  if (res == kOk) {
    const uint32_t mask = get_planned_inversion_mask(io);
    if (mask != 0) {
      io.set_line_inverse(target, mask);
    }
  }
  return res;
}

int UartSandbox::resolve_target_uart_for_config(int requested_uart, int baud_rate, int parity) {
  // If console UART0 is requested, verify if the parameters match the system console (115200 8N1).
  // Any non-console configuration (e.g. 2400 baud, 8E1) is an HVAC reconfig mistakenly targeting UART0.
  // Because OpenHVAC has only ONE physical HVAC bus, remap it to DESIGNATED_HVAC_UART (UART1).
  if (requested_uart == SYSTEM_CONSOLE_UART) {
    if (!is_console_config_permitted(baud_rate, parity)) {
      return DESIGNATED_HVAC_UART;
    }
    return SYSTEM_CONSOLE_UART;
  }
  // All other requested ports map directly to the designated HVAC port
  return DESIGNATED_HVAC_UART;
}

int UartSandbox::resolve_target_uart_for_pin(int requested_uart, int tx_pin, int rx_pin) {
  if (requested_uart == SYSTEM_CONSOLE_UART) {
    if (!is_console_pin_permitted(tx_pin, rx_pin)) {
      return DESIGNATED_HVAC_UART;
    }
    return SYSTEM_CONSOLE_UART;
  }
  return DESIGNATED_HVAC_UART;
}

int UartSandbox::resolve_target_uart_for_baud(int requested_uart, uint32_t baud_rate) {
  if (requested_uart == SYSTEM_CONSOLE_UART) {
    if (!is_console_baud_permitted(baud_rate)) {
      return DESIGNATED_HVAC_UART;
    }
    return SYSTEM_CONSOLE_UART;
  }
  return DESIGNATED_HVAC_UART;
}

bool UartSandbox::is_console_config_permitted(int baud_rate, int parity) {
  // Console invariant: 115200 baud, Parity Disabled (8N1)
  return (baud_rate == 115200 && parity == 0);
}

bool UartSandbox::is_console_pin_permitted(int tx_pin, int rx_pin) {
  // Console invariant: GPIO1 (TX) and GPIO3 (RX) or -1 (UART_PIN_NO_CHANGE)
  const bool tx_ok = (tx_pin == CONSOLE_TX_PIN || tx_pin == -1);
  const bool rx_ok = (rx_pin == CONSOLE_RX_PIN || rx_pin == -1);
  return (tx_ok && rx_ok);
}

bool UartSandbox::is_console_baud_permitted(uint32_t baud_rate) {
  // Console invariant: 115200 baud
  return (baud_rate == 115200);
}

bool UartSandbox::is_uart_driver_delete_permitted(int uart_num) {
  // Console driver (UART0) must never be deleted at runtime; designated HVAC UART is permitted
  return (uart_num != SYSTEM_CONSOLE_UART);
}

bool UartSandbox::is_gpio_reset_permitted(int gpio_num) {
  // Protect core system silicon: Console (1, 3), GPIO2 (strapping; LED on Rev 1.0, RX pull-up on UART Rev 1.1) and
  // GPIO33 (rail ADC on Rev 1.0, RX level sense on UART Rev 1.1). The same pins on every board.
  // Also protect designated HVAC bus pins (GPIO 16, 17) from runtime reset.
  // Calling gpio_reset_pin on active serial lines turns off drivers and pullups,
  // creating floating line drops (~2.5ms LOW) that decode as phantom 0xE0/0xC0 frames.
  if (gpio_num == CONSOLE_TX_PIN || gpio_num == CONSOLE_RX_PIN ||
      gpio_num == HVAC_TX_PIN || gpio_num == HVAC_RX_PIN ||
      gpio_num == 2 || gpio_num == 33) {
    return false;
  }
  return true;
}

bool UartSandbox::is_hvac_pin_assignment_valid(int tx_pin, int rx_pin) {
  // HVAC UART can never borrow or steal system console pins (1, 3) or critical strapping/ADC (2, 33)
  if (tx_pin == CONSOLE_TX_PIN || tx_pin == CONSOLE_RX_PIN || tx_pin == 2 || tx_pin == 33) {
    return false;
  }
  if (rx_pin == CONSOLE_TX_PIN || rx_pin == CONSOLE_RX_PIN || rx_pin == 2 || rx_pin == 33) {
    return false;
  }
  return true;
}

}  // namespace openhvac_core
}  // namespace esphome

#ifdef USE_ESP32

#include "../hardware/hardware_identity.h"

static_assert(esphome::openhvac_core::UART_RXD_INVERT_BIT == static_cast<uint32_t>(UART_SIGNAL_RXD_INV),
              "bus_plan.h: RX inversion bit differs from ESP-IDF");
static_assert(esphome::openhvac_core::UART_TXD_INVERT_BIT == static_cast<uint32_t>(UART_SIGNAL_TXD_INV),
              "bus_plan.h: TX inversion bit differs from ESP-IDF");

extern "C" {

// Real ESP-IDF implementations provided by libdriver.a
extern esp_err_t __real_uart_param_config(uart_port_t uart_num, const uart_config_t *uart_config);
extern esp_err_t __real_uart_set_pin(uart_port_t uart_num, int tx_io_num, int rx_io_num, int rts_io_num, int cts_io_num);
extern esp_err_t __real_uart_set_baudrate(uart_port_t uart_num, uint32_t baud_rate);
extern esp_err_t __real_uart_set_line_inverse(uart_port_t uart_num, uint32_t inverse_mask);
extern esp_err_t __real_uart_driver_delete(uart_port_t uart_num);
extern esp_err_t __real_gpio_reset_pin(gpio_num_t gpio_num);

}  // extern "C"

namespace {

// What the guard uses on the device. set_line_inverse goes through the wrapper below, which decides the same way.
const esphome::openhvac_core::UartPinPorts DEVICE_PORTS{
    [](int uart, int tx, int rx, int rts, int cts) -> int {
      return __real_uart_set_pin(static_cast<uart_port_t>(uart), tx, rx, rts, cts);
    },
    [](int uart, uint32_t mask) { uart_set_line_inverse(static_cast<uart_port_t>(uart), mask); },
    &esphome::openhvac_core::device_bus_verdict,
    []() -> const esphome::openhvac_core::BoardProfile * {
      esphome::openhvac_core::device_identity().ensure_resolved();
      return esphome::openhvac_core::device_identity().get_pin_profile();
    },
};

}  // namespace

namespace esphome {
namespace openhvac_core {

void UartSandbox::apply_line_settings(const LineSettings &brand) { apply_line_settings(DEVICE_PORTS, brand); }

}  // namespace openhvac_core
}  // namespace esphome

extern "C" {

/**
 * @brief GNU ld wrapper for uart_param_config.
 * Protects UART_NUM_0 (System Console); auto-redirects rogue HVAC reconfigs to UART_NUM_1.
 */
esp_err_t __wrap_uart_param_config(uart_port_t uart_num, const uart_config_t *uart_config) {
  if (uart_config == nullptr) {
    return __real_uart_param_config(uart_num, uart_config);
  }

  int target = esphome::openhvac_core::UartSandbox::resolve_target_uart_for_config(
      static_cast<int>(uart_num), uart_config->baud_rate, static_cast<int>(uart_config->parity));

  if (target != static_cast<int>(uart_num)) {
    esphome::openhvac_core::s_redirected_param_reconfigs++;
    char buf[160];
    snprintf(buf, sizeof(buf),
             "[OPENHVAC SANDBOX] Auto-redirected rogue config from UART0 -> HVAC UART%d (baud=%d, parity=%d)\n",
             target, uart_config->baud_rate, static_cast<int>(uart_config->parity));
    fputs(buf, stdout);
    fflush(stdout);
    return __real_uart_param_config(static_cast<uart_port_t>(target), uart_config);
  }

  return __real_uart_param_config(uart_num, uart_config);
}

/**
 * @brief GNU ld wrapper for uart_set_pin.
 * The bus gate and the pin rules are in UartSandbox::set_pin(): no pins on a board that may not use the bus, no stealing
 * of GPIO 1/3, rogue HVAC pin assignments redirected to UART_NUM_1.
 */
esp_err_t __wrap_uart_set_pin(uart_port_t uart_num, int tx_io_num, int rx_io_num, int rts_io_num, int cts_io_num) {
  return esphome::openhvac_core::UartSandbox::set_pin(DEVICE_PORTS, static_cast<int>(uart_num), tx_io_num, rx_io_num,
                                                      rts_io_num, cts_io_num);
}

/**
 * @brief GNU ld wrapper for uart_set_baudrate.
 * Prevents shifting UART_NUM_0; auto-redirects rogue HVAC baud shifts to UART_NUM_1.
 */
esp_err_t __wrap_uart_set_baudrate(uart_port_t uart_num, uint32_t baud_rate) {
  int target = esphome::openhvac_core::UartSandbox::resolve_target_uart_for_baud(
      static_cast<int>(uart_num), baud_rate);

  if (target != static_cast<int>(uart_num)) {
    esphome::openhvac_core::s_redirected_baud_reconfigs++;
    char buf[160];
    snprintf(buf, sizeof(buf),
             "[OPENHVAC SANDBOX] Auto-redirected rogue baud shift from UART0 -> HVAC UART%d (baud=%" PRIu32 ")\n",
             target, baud_rate);
    fputs(buf, stdout);
    fflush(stdout);
    return __real_uart_set_baudrate(static_cast<uart_port_t>(target), baud_rate);
  }

  return __real_uart_set_baudrate(uart_num, baud_rate);
}

/**
 * @brief GNU ld wrapper for uart_driver_delete.
 * Prevents tearing down the UART_NUM_0 console driver; 100% permitted on designated HVAC UART.
 */
esp_err_t __wrap_uart_driver_delete(uart_port_t uart_num) {
  if (uart_num == static_cast<uart_port_t>(esphome::openhvac_core::SYSTEM_CONSOLE_UART)) {
    esphome::openhvac_core::s_blocked_driver_deletes++;
    fputs("[OPENHVAC SANDBOX] Blocked rogue attempt to delete console UART0 driver!\n", stdout);
    fflush(stdout);
    return ESP_ERR_INVALID_ARG;
  }
  return __real_uart_driver_delete(uart_num);
}

/**
 * @brief GNU ld wrapper for uart_set_line_inverse.
 * The HVAC UART always gets the inversion of the board and brand (plan_bus), whatever a caller asks for; every other
 * port, the console included, passes through.
 */
esp_err_t __wrap_uart_set_line_inverse(uart_port_t uart_num, uint32_t inverse_mask) {
  return __real_uart_set_line_inverse(uart_num, esphome::openhvac_core::UartSandbox::filter_line_inversion(
                                                    DEVICE_PORTS, static_cast<int>(uart_num), inverse_mask));
}

/**
 * @brief GNU ld wrapper for gpio_reset_pin.
 * Protects critical system silicon pins (GPIO 1, 3, 2, 33) and HVAC bus pins (GPIO 16, 17)
 * from being reset/floated at runtime. Returns ESP_OK safely so third-party driver recovery
 * sequences proceed without failure, while preventing physical line dips and framing glitches.
 */
esp_err_t __wrap_gpio_reset_pin(gpio_num_t gpio_num) {
  if (!esphome::openhvac_core::UartSandbox::is_gpio_reset_permitted(static_cast<int>(gpio_num))) {
    esphome::openhvac_core::s_blocked_gpio_resets++;
    char buf[128];
    snprintf(buf, sizeof(buf), "[OPENHVAC SANDBOX] Blocked unauthorized reset of protected GPIO %d\n", static_cast<int>(gpio_num));
    fputs(buf, stdout);
    fflush(stdout);
    return ESP_OK;
  }
  return __real_gpio_reset_pin(gpio_num);
}

}  // extern "C"

#endif  // USE_ESP32
