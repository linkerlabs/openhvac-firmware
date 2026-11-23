#include "framework/test_framework.h"
#include "modules/hvac/uart_sandbox.h"

using namespace esphome::openhvac_core;

TEST_CASE(test_uart_sandbox_initial_state) {
  UartSandbox::reset_counters();
  CHECK_EQ(UartSandbox::get_redirected_param_reconfig_count(), 0u);
  CHECK_EQ(UartSandbox::get_redirected_pin_reconfig_count(), 0u);
  CHECK_EQ(UartSandbox::get_redirected_baud_reconfig_count(), 0u);
  CHECK_EQ(UartSandbox::get_blocked_driver_delete_count(), 0u);
  CHECK_EQ(UartSandbox::get_blocked_gpio_reset_count(), 0u);
}

TEST_CASE(test_uart_sandbox_target_redirection_for_config) {
  // 1. Legitimate ESPHome Logger setup targeting UART0 (115200 baud, 8N1): stays on UART0
  CHECK_EQ(UartSandbox::resolve_target_uart_for_config(SYSTEM_CONSOLE_UART, 115200, 0), SYSTEM_CONSOLE_UART);

  // 2. Misaddressed Mitsubishi CN105 config targeting UART0 (2400 baud, 8E1): redirected to UART1
  CHECK_EQ(UartSandbox::resolve_target_uart_for_config(SYSTEM_CONSOLE_UART, 2400, 2), DESIGNATED_HVAC_UART);

  // 3. Misaddressed Daikin S21 config targeting UART0 (2400 baud, 8E2): redirected to UART1
  CHECK_EQ(UartSandbox::resolve_target_uart_for_config(SYSTEM_CONSOLE_UART, 2400, 0), DESIGNATED_HVAC_UART);

  // 4. Misaddressed Midea / Panasonic config targeting UART0 (9600 baud): redirected to UART1
  CHECK_EQ(UartSandbox::resolve_target_uart_for_config(SYSTEM_CONSOLE_UART, 9600, 0), DESIGNATED_HVAC_UART);

  // 5. Configs natively targeting the designated HVAC port (UART1): stay on UART1
  CHECK_EQ(UartSandbox::resolve_target_uart_for_config(DESIGNATED_HVAC_UART, 2400, 2), DESIGNATED_HVAC_UART);
  CHECK_EQ(UartSandbox::resolve_target_uart_for_config(DESIGNATED_HVAC_UART, 9600, 0), DESIGNATED_HVAC_UART);

  // 6. Configs targeting unmapped UART2: corralled into the single designated HVAC port (UART1)
  CHECK_EQ(UartSandbox::resolve_target_uart_for_config(2, 2400, 2), DESIGNATED_HVAC_UART);
}

TEST_CASE(test_uart_sandbox_target_redirection_for_pin) {
  // 1. Legitimate console pins on UART0: stays on UART0
  CHECK_EQ(UartSandbox::resolve_target_uart_for_pin(SYSTEM_CONSOLE_UART, 1, 3), SYSTEM_CONSOLE_UART);
  CHECK_EQ(UartSandbox::resolve_target_uart_for_pin(SYSTEM_CONSOLE_UART, -1, -1), SYSTEM_CONSOLE_UART);

  // 2. Misaddressed HVAC pins targeting UART0 (GPIO 17 TX, GPIO 16 RX): redirected to UART1
  CHECK_EQ(UartSandbox::resolve_target_uart_for_pin(SYSTEM_CONSOLE_UART, 17, 16), DESIGNATED_HVAC_UART);

  // 3. Misaddressed Atom S3 pins targeting UART0 (GPIO 1 TX, GPIO 2 RX): redirected to UART1
  CHECK_EQ(UartSandbox::resolve_target_uart_for_pin(SYSTEM_CONSOLE_UART, 1, 2), DESIGNATED_HVAC_UART);

  // 4. Pins natively targeting UART1: stay on UART1
  CHECK_EQ(UartSandbox::resolve_target_uart_for_pin(DESIGNATED_HVAC_UART, 17, 16), DESIGNATED_HVAC_UART);
}

TEST_CASE(test_uart_sandbox_target_redirection_for_baud) {
  // 1. Legitimate console baud rate on UART0: stays on UART0
  CHECK_EQ(UartSandbox::resolve_target_uart_for_baud(SYSTEM_CONSOLE_UART, 115200), SYSTEM_CONSOLE_UART);

  // 2. Misaddressed baud rates targeting UART0: redirected to UART1
  CHECK_EQ(UartSandbox::resolve_target_uart_for_baud(SYSTEM_CONSOLE_UART, 2400), DESIGNATED_HVAC_UART);
  CHECK_EQ(UartSandbox::resolve_target_uart_for_baud(SYSTEM_CONSOLE_UART, 9600), DESIGNATED_HVAC_UART);
  CHECK_EQ(UartSandbox::resolve_target_uart_for_baud(SYSTEM_CONSOLE_UART, 19200), DESIGNATED_HVAC_UART);

  // 3. Baud rates natively targeting UART1: stay on UART1
  CHECK_EQ(UartSandbox::resolve_target_uart_for_baud(DESIGNATED_HVAC_UART, 2400), DESIGNATED_HVAC_UART);
  CHECK_EQ(UartSandbox::resolve_target_uart_for_baud(DESIGNATED_HVAC_UART, 9600), DESIGNATED_HVAC_UART);
}

TEST_CASE(test_uart_sandbox_console_config_permitted) {
  // 1. Legitimate ESPHome Logger setup: 115200 baud, 8N1 (parity disabled)
  CHECK(UartSandbox::is_console_config_permitted(115200, 0));

  // 2. Non-console parameters are not permitted on UART0
  CHECK_FALSE(UartSandbox::is_console_config_permitted(2400, 0));
  CHECK_FALSE(UartSandbox::is_console_config_permitted(115200, 2));
  CHECK_FALSE(UartSandbox::is_console_config_permitted(2400, 2));
  CHECK_FALSE(UartSandbox::is_console_config_permitted(9600, 0));
}

TEST_CASE(test_uart_sandbox_console_pin_permitted) {
  // 1. Legitimate ESP32 hardware UART0 console pins: GPIO 1 (TX) and GPIO 3 (RX)
  CHECK(UartSandbox::is_console_pin_permitted(1, 3));
  CHECK(UartSandbox::is_console_pin_permitted(-1, -1));
  CHECK(UartSandbox::is_console_pin_permitted(1, -1));
  CHECK(UartSandbox::is_console_pin_permitted(-1, 3));

  // 2. Non-console pins are not permitted on UART0
  CHECK_FALSE(UartSandbox::is_console_pin_permitted(17, 16));
  CHECK_FALSE(UartSandbox::is_console_pin_permitted(1, 2));
  CHECK_FALSE(UartSandbox::is_console_pin_permitted(21, 22));
}

TEST_CASE(test_uart_sandbox_console_baud_permitted) {
  // 1. Legitimate console baud rate
  CHECK(UartSandbox::is_console_baud_permitted(115200));

  // 2. Non-console baud rates are not permitted on UART0
  CHECK_FALSE(UartSandbox::is_console_baud_permitted(2400));
  CHECK_FALSE(UartSandbox::is_console_baud_permitted(9600));
  CHECK_FALSE(UartSandbox::is_console_baud_permitted(19200));
}

TEST_CASE(test_uart_sandbox_uart_driver_delete_permitted) {
  // 1. Console UART0 driver must NEVER be deleted
  CHECK_FALSE(UartSandbox::is_uart_driver_delete_permitted(SYSTEM_CONSOLE_UART));

  // 2. Designated HVAC UART (UART1) is 100% permitted to delete/reinstall
  CHECK(UartSandbox::is_uart_driver_delete_permitted(DESIGNATED_HVAC_UART));
}

TEST_CASE(test_uart_sandbox_gpio_reset_permitted) {
  // 1. Protected System Silicon Pins (Reset strictly blocked)
  CHECK_FALSE(UartSandbox::is_gpio_reset_permitted(1));   // Console TX
  CHECK_FALSE(UartSandbox::is_gpio_reset_permitted(3));   // Console RX
  CHECK_FALSE(UartSandbox::is_gpio_reset_permitted(2));   // Status LED / Strapping pin
  CHECK_FALSE(UartSandbox::is_gpio_reset_permitted(33));  // Buck ADC 3.3V rail monitor

  // 2. Designated HVAC Bus Pins (Protected from runtime reset to prevent 0xE0/0xC0 glitch frames)
  CHECK_FALSE(UartSandbox::is_gpio_reset_permitted(16));  // HVAC RX
  CHECK_FALSE(UartSandbox::is_gpio_reset_permitted(17));  // HVAC TX

  // 3. General purpose user pins (100% permitted)
  CHECK(UartSandbox::is_gpio_reset_permitted(4));
  CHECK(UartSandbox::is_gpio_reset_permitted(5));
}

TEST_CASE(test_uart_sandbox_hvac_pin_assignment_valid) {
  // 1. Designated HVAC pins (GPIO 16 & 17) are 100% valid
  CHECK(UartSandbox::is_hvac_pin_assignment_valid(17, 16));
  CHECK(UartSandbox::is_hvac_pin_assignment_valid(-1, -1));

  // 2. Attempting to steal console pins for HVAC is strictly invalid
  CHECK_FALSE(UartSandbox::is_hvac_pin_assignment_valid(1, 16));
  CHECK_FALSE(UartSandbox::is_hvac_pin_assignment_valid(17, 3));
  CHECK_FALSE(UartSandbox::is_hvac_pin_assignment_valid(1, 3));

  // 3. Attempting to borrow strapping (2) or ADC (33) for HVAC is invalid
  CHECK_FALSE(UartSandbox::is_hvac_pin_assignment_valid(2, 16));
  CHECK_FALSE(UartSandbox::is_hvac_pin_assignment_valid(17, 33));
}

TEST_CASE(test_uart_sandbox_active_inversion_mask) {
  UartSandbox::reset_counters();
  CHECK_EQ(UartSandbox::get_active_inversion_mask(), 0u);

  // Set active line inversion mask (e.g. RXD_INV | TXD_INV = 3)
  UartSandbox::set_active_inversion_mask(0x03u);
  CHECK_EQ(UartSandbox::get_active_inversion_mask(), 0x03u);

  // Reset counters must clear active inversion mask to default clean state
  UartSandbox::reset_counters();
  CHECK_EQ(UartSandbox::get_active_inversion_mask(), 0u);
}
