#pragma once

#include <cstdint>

#include "../hardware/board_profile.h"

namespace esphome {
namespace openhvac_core {

// How the HVAC UART has to be set up for one board and one brand. Pure: no hardware calls, logging or state.

// What the unit's line needs at the connector. Never the board's own circuit: that is in the board table.
struct LineSettings {
  bool inv_rx{false};
  bool inv_tx{false};
};

struct BusPlan {
  int8_t tx{NO_PIN};
  int8_t rx{NO_PIN};
  int8_t dir{NO_PIN};  // RS485 direction pin. `dir` and `half_duplex` are only carried: nothing acts on them yet.
  bool rx_inverted{false};  // the ESP32 inverts the signal
  bool tx_inverted{false};
  bool half_duplex{false};
};

// Each line on its own: the ESP32 inverts it when the board or the unit inverts it, but not both.
BusPlan plan_bus(const BoardProfile &board, const LineSettings &brand);

// The values of ESP-IDF's UART_SIGNAL_RXD_INV and UART_SIGNAL_TXD_INV, so that host builds need no IDF header.
// uart_sandbox.cpp checks them against the IDF at compile time.
inline constexpr uint32_t UART_RXD_INVERT_BIT = 1u << 2;
inline constexpr uint32_t UART_TXD_INVERT_BIT = 1u << 5;

// The mask uart_set_line_inverse() takes.
constexpr uint32_t uart_inversion_mask(bool rx_inverted, bool tx_inverted) {
  return (rx_inverted ? UART_RXD_INVERT_BIT : 0u) | (tx_inverted ? UART_TXD_INVERT_BIT : 0u);
}

}  // namespace openhvac_core
}  // namespace esphome
