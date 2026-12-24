// The bus plan of a board and a brand, and how the UART guard applies its line inversion.
#include "framework/test_framework.h"
#include "modules/hardware/board_descriptor.h"
#include "modules/hardware/board_variants.h"
#include "modules/hvac/bus_plan.h"
#include "modules/hvac/uart_sandbox.h"

#include <vector>

using namespace esphome::openhvac_core;

namespace {

constexpr uint32_t BOTH = UART_RXD_INVERT_BIT | UART_TXD_INVERT_BIT;

BoardProfile board_with(bool rx_inverted, bool tx_inverted) {
  BoardProfile b;
  b.bus = {.rx = 16, .tx = 17, .rx_inverted = rx_inverted, .tx_inverted = tx_inverted};
  return b;
}

// Fakes behind the UART wrappers.
struct Inversion {
  int uart;
  uint32_t mask;
};
std::vector<Inversion> g_set;
const BoardProfile *g_board = nullptr;
int g_board_asked = 0;
int g_pins = 0;

const UartPinPorts PORTS{
    [](int, int, int, int, int) -> int {
      g_pins++;
      return 0;
    },
    [](int uart, uint32_t mask) { g_set.push_back({uart, mask}); },
    []() { return g_board != nullptr ? BusVerdict::ALLOWED : BusVerdict::REVISION_NOT_SUPPORTED; },
    []() -> const BoardProfile * {
      g_board_asked++;
      return g_board;
    },
};

void reset(const BoardProfile *board) {
  UartSandbox::reset_counters();
  g_set.clear();
  g_board = board;
  g_board_asked = 0;
  g_pins = 0;
}

// ESPHome's IDFUARTComponent::load_settings(): inversion (none, its pins are not inverted), pins, inversion again. Returns
// what the two inversion calls put on the port; the one set_pin() makes itself is in g_set.
std::vector<uint32_t> esphome_uart_setup() {
  std::vector<uint32_t> out;
  out.push_back(UartSandbox::filter_line_inversion(PORTS, 1, 0));
  UartSandbox::set_pin(PORTS, 1, 17, 16, -1, -1);
  out.push_back(UartSandbox::filter_line_inversion(PORTS, 1, 0));
  return out;
}

}  // namespace

TEST_CASE(bus_plan_inverts_a_line_when_the_board_or_the_unit_does_but_not_both) {
  for (int i = 0; i < 16; i++) {
    const bool board_rx = i & 1, board_tx = i & 2, unit_rx = i & 4, unit_tx = i & 8;
    const BusPlan p = plan_bus(board_with(board_rx, board_tx), {unit_rx, unit_tx});
    CHECK_EQ(p.rx_inverted, board_rx != unit_rx);
    CHECK_EQ(p.tx_inverted, board_tx != unit_tx);
    CHECK_EQ(uart_inversion_mask(p.rx_inverted, p.tx_inverted),
             (board_rx != unit_rx ? UART_RXD_INVERT_BIT : 0u) | (board_tx != unit_tx ? UART_TXD_INVERT_BIT : 0u));
  }
}

TEST_CASE(bus_plan_lines_are_independent) {
  for (int i = 0; i < 16; i++) {
    const BoardProfile b = board_with(i & 1, i & 2);
    const LineSettings s{(i & 4) != 0, (i & 8) != 0};
    const BusPlan p = plan_bus(b, s);
    const BusPlan rx_board = plan_bus(board_with(!(i & 1), i & 2), s);
    const BusPlan rx_unit = plan_bus(b, {!s.inv_rx, s.inv_tx});
    const BusPlan tx_board = plan_bus(board_with(i & 1, !(i & 2)), s);
    const BusPlan tx_unit = plan_bus(b, {s.inv_rx, !s.inv_tx});
    for (const BusPlan &other : {rx_board, rx_unit}) {
      CHECK_EQ(other.tx_inverted, p.tx_inverted);
      CHECK(other.rx_inverted != p.rx_inverted);
    }
    for (const BusPlan &other : {tx_board, tx_unit}) {
      CHECK_EQ(other.rx_inverted, p.rx_inverted);
      CHECK(other.tx_inverted != p.tx_inverted);
    }
  }
}

TEST_CASE(bus_plan_of_the_table_boards) {
  const BusPlan r10 = plan_bus(*find_board_profile("OH", 1, 0, false), {});
  CHECK_EQ(r10.tx, 17);
  CHECK_EQ(r10.rx, 16);
  CHECK_EQ(r10.dir, NO_PIN);
  CHECK_FALSE(r10.half_duplex);
  CHECK_EQ(uart_inversion_mask(r10.rx_inverted, r10.tx_inverted), 0u);

  const BusPlan r11 = plan_bus(*find_board_profile("OH", 1, 1, false), {});
  CHECK_EQ(r11.tx, 17);
  CHECK_EQ(r11.rx, 16);
  CHECK_EQ(r11.dir, NO_PIN);
  CHECK_FALSE(r11.half_duplex);
  CHECK_EQ(uart_inversion_mask(r11.rx_inverted, r11.tx_inverted), BOTH);

  const BusPlan rs485 = plan_bus(*find_board_profile("OH", 1, 1, true), {});
  CHECK_EQ(rs485.tx, 17);
  CHECK_EQ(rs485.rx, 16);
  CHECK_EQ(rs485.dir, 15);
  CHECK(rs485.half_duplex);
  CHECK_EQ(uart_inversion_mask(rs485.rx_inverted, rs485.tx_inverted), 0u);
}

TEST_CASE(guard_keeps_the_plan_against_a_request_for_no_inversion) {
  const BoardProfile b = board_with(true, false);
  reset(&b);
  CHECK_EQ(UartSandbox::filter_line_inversion(PORTS, 1, 0), UART_RXD_INVERT_BIT);  // the board's own, before any brand
  UartSandbox::apply_line_settings(PORTS, {false, true});
  CHECK_EQ(g_set.size(), 1u);
  CHECK_EQ(g_set[0].uart, 1);
  CHECK_EQ(g_set[0].mask, BOTH);
  CHECK_EQ(UartSandbox::filter_line_inversion(PORTS, 1, 0), BOTH);
  CHECK_EQ(UartSandbox::filter_line_inversion(PORTS, 1, BOTH), BOTH);
  CHECK_EQ(UartSandbox::get_ignored_inversion_count(), 0u);
  // Another non-zero mask loses as well, and is counted
  CHECK_EQ(UartSandbox::filter_line_inversion(PORTS, 1, UART_TXD_INVERT_BIT), BOTH);
  CHECK_EQ(UartSandbox::filter_line_inversion(PORTS, 1, UART_TXD_INVERT_BIT), BOTH);
  CHECK_EQ(UartSandbox::get_ignored_inversion_count(), 2u);
  reset(nullptr);
}

TEST_CASE(guard_clears_the_inversion_of_a_reset_recipe) {
  const BoardProfile *r10 = find_board_profile("OH", 1, 0, false);
  reset(r10);
  UartSandbox::apply_line_settings(PORTS, {true, true});
  UartSandbox::apply_line_settings(PORTS, {});
  CHECK_EQ(g_set.size(), 2u);
  CHECK_EQ(g_set[0].mask, BOTH);
  CHECK_EQ(g_set[1].mask, 0u);
  reset(nullptr);
}

TEST_CASE(guard_keeps_both_lines_when_the_uart_is_set_up_again) {
  reset(find_board_profile("OH", 1, 0, false));
  for (uint32_t mask : esphome_uart_setup()) CHECK_EQ(mask, 0u);
  CHECK(g_set.empty());  // Rev 1.0 with default settings: set_pin() sets no inversion
  UartSandbox::apply_line_settings(PORTS, {true, true});
  g_set.clear();
  for (int again = 0; again < 2; again++) {
    for (uint32_t mask : esphome_uart_setup()) CHECK_EQ(mask, BOTH);
  }
  CHECK_EQ(g_set.size(), 2u);
  for (const Inversion &s : g_set) CHECK_EQ(s.mask, BOTH);
  reset(nullptr);
}

TEST_CASE(guard_passes_the_console_uart_through) {
  const BoardProfile b = board_with(true, true);
  reset(&b);
  UartSandbox::apply_line_settings(PORTS, {});
  g_board_asked = 0;
  for (int uart : {0, 2}) {
    CHECK_EQ(UartSandbox::filter_line_inversion(PORTS, uart, 0), 0u);
    CHECK_EQ(UartSandbox::filter_line_inversion(PORTS, uart, UART_TXD_INVERT_BIT), UART_TXD_INVERT_BIT);
    CHECK_EQ(UartSandbox::resolve_line_inversion(uart, 0, BOTH), 0u);
  }
  CHECK_EQ(UartSandbox::resolve_line_inversion(1, 0, BOTH), BOTH);
  CHECK_EQ(UartSandbox::resolve_line_inversion(1, BOTH, 0), 0u);
  CHECK_EQ(UartSandbox::set_pin(PORTS, 0, 1, 3, -1, -1), 0);
  CHECK_EQ(g_board_asked, 0);  // the console never makes the identity be read
  CHECK_EQ(g_set.size(), 1u);  // only the apply_line_settings() above
  CHECK_EQ(UartSandbox::get_ignored_inversion_count(), 0u);
  reset(nullptr);
}

TEST_CASE(guard_on_a_refused_board_connects_and_inverts_nothing) {
  reset(nullptr);
  for (uint32_t mask : esphome_uart_setup()) CHECK_EQ(mask, 0u);
  UartSandbox::apply_line_settings(PORTS, {true, true});  // a stored recipe on a board with the bus off
  CHECK_EQ(g_set.size(), 1u);
  CHECK_EQ(g_set[0].mask, 0u);
  CHECK_EQ(UartSandbox::filter_line_inversion(PORTS, 1, BOTH), 0u);
  CHECK_EQ(g_pins, 0);
  reset(nullptr);
}
