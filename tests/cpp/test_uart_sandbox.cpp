#include "framework/test_framework.h"
#include "modules/uart_sandbox.h"

using namespace esphome::openhvac_core;

TEST_CASE(test_uart_sandbox_initial_state) {
  UartSandbox::reset_counters();
  CHECK_EQ(UartSandbox::get_blocked_param_reconfig_count(), 0u);
  CHECK_EQ(UartSandbox::get_blocked_pin_reconfig_count(), 0u);
  CHECK_EQ(UartSandbox::get_blocked_baud_reconfig_count(), 0u);
  CHECK_EQ(UartSandbox::get_blocked_driver_delete_count(), 0u);
  CHECK_EQ(UartSandbox::get_blocked_gpio_reset_count(), 0u);
}

TEST_CASE(test_uart_sandbox_console_config_permitted) {
  // 1. Legitimate ESPHome Logger setup: 115200 baud, 8N1 (parity disabled)
  CHECK(UartSandbox::is_console_config_permitted(115200, 0));

  // 2. Rogue Mitsubishi CN105 baud rate (2400 baud)
  CHECK_FALSE(UartSandbox::is_console_config_permitted(2400, 0));

  // 3. Rogue parity mode (e.g. EVEN parity = 2)
  CHECK_FALSE(UartSandbox::is_console_config_permitted(115200, 2));

  // 4. Combined rogue Mitsubishi CN105 config (2400 baud, 8E1)
  CHECK_FALSE(UartSandbox::is_console_config_permitted(2400, 2));

  // 5. Rogue Daikin S21 / Panasonic baud rates
  CHECK_FALSE(UartSandbox::is_console_config_permitted(9600, 0));
  CHECK_FALSE(UartSandbox::is_console_config_permitted(19200, 0));
}

TEST_CASE(test_uart_sandbox_console_pin_permitted) {
  // 1. Legitimate ESP32 hardware UART0 console pins: GPIO 1 (TX) and GPIO 3 (RX)
  CHECK(UartSandbox::is_console_pin_permitted(1, 3));

  // 2. Legitimate NO_CHANGE sentinel (-1)
  CHECK(UartSandbox::is_console_pin_permitted(-1, -1));
  CHECK(UartSandbox::is_console_pin_permitted(1, -1));
  CHECK(UartSandbox::is_console_pin_permitted(-1, 3));

  // 3. Rogue Mitsubishi CN105 pins (GPIO 17 TX, GPIO 16 RX)
  CHECK_FALSE(UartSandbox::is_console_pin_permitted(17, 16));

  // 4. Rogue M5Stack / Atom S3 pins (GPIO 1 TX, GPIO 2 RX)
  CHECK_FALSE(UartSandbox::is_console_pin_permitted(1, 2));

  // 5. Rogue arbitrary GPIO mappings
  CHECK_FALSE(UartSandbox::is_console_pin_permitted(21, 22));
  CHECK_FALSE(UartSandbox::is_console_pin_permitted(4, 5));
}

TEST_CASE(test_uart_sandbox_console_baud_permitted) {
  // 1. Legitimate console baud rate
  CHECK(UartSandbox::is_console_baud_permitted(115200));

  // 2. Rogue baud rates targeting UART0
  CHECK_FALSE(UartSandbox::is_console_baud_permitted(2400));
  CHECK_FALSE(UartSandbox::is_console_baud_permitted(9600));
  CHECK_FALSE(UartSandbox::is_console_baud_permitted(19200));
  CHECK_FALSE(UartSandbox::is_console_baud_permitted(57600));
}

TEST_CASE(test_uart_sandbox_uart_driver_delete_permitted) {
  // 1. Console UART0 driver must NEVER be deleted
  CHECK_FALSE(UartSandbox::is_uart_driver_delete_permitted(0));

  // 2. Designated HVAC UARTs (UART1 and UART2) are 100% permitted to delete/reinstall
  CHECK(UartSandbox::is_uart_driver_delete_permitted(1));
  CHECK(UartSandbox::is_uart_driver_delete_permitted(2));
}

TEST_CASE(test_uart_sandbox_gpio_reset_permitted) {
  // 1. Protected System Silicon Pins (Reset strictly blocked)
  CHECK_FALSE(UartSandbox::is_gpio_reset_permitted(1));   // Console TX
  CHECK_FALSE(UartSandbox::is_gpio_reset_permitted(3));   // Console RX
  CHECK_FALSE(UartSandbox::is_gpio_reset_permitted(2));   // Status LED / Strapping pin
  CHECK_FALSE(UartSandbox::is_gpio_reset_permitted(33));  // Buck ADC 3.3V rail monitor

  // 2. Designated HVAC Bus Pins (100% permitted for guest drivers)
  CHECK(UartSandbox::is_gpio_reset_permitted(16));  // HVAC RX
  CHECK(UartSandbox::is_gpio_reset_permitted(17));  // HVAC TX

  // 3. General purpose user pins (100% permitted)
  CHECK(UartSandbox::is_gpio_reset_permitted(4));
  CHECK(UartSandbox::is_gpio_reset_permitted(5));
  CHECK(UartSandbox::is_gpio_reset_permitted(18));
  CHECK(UartSandbox::is_gpio_reset_permitted(19));
}
