#include "bus_plan.h"

namespace esphome {
namespace openhvac_core {

BusPlan plan_bus(const BoardProfile &board, const LineSettings &brand) {
  BusPlan plan;
  plan.tx = board.bus.tx;
  plan.rx = board.bus.rx;
  plan.dir = board.rs485_dir_pin;
  plan.rx_inverted = board.bus.rx_inverted != brand.inv_rx;
  plan.tx_inverted = board.bus.tx_inverted != brand.inv_tx;
  plan.half_duplex = plan.dir != NO_PIN;
  return plan;
}

}  // namespace openhvac_core
}  // namespace esphome
