#pragma once

#include <cstdint>

namespace esphome {
namespace openhvac_core {

enum class BusState : uint8_t;  // Defined in bus_monitor.h

/// Plain value copy of the HVAC bus state. String pointers reference storage owned by BusMonitor
/// (active recipe id) or static literals; they stay valid for the lifetime of the monitor.
struct BusSnapshot {
  BusState state{static_cast<BusState>(0)};  // BOOT_GRACE
  bool hvac_online{false};
  bool polarity_fault{false};  // Break-detect only; configured inversion is not a fault
  uint16_t latency_ms{0};
  uint32_t framing_errors{0};
  uint32_t parity_errors{0};
  uint32_t fifo_overflows{0};
  uint32_t break_detects{0};
  const char *recipe_id{""};  // "" on the compiled base
  const char *recipe_src{"compiled"};
  uint8_t recipe_ovr{0};
  uint8_t uart_cfg{0};
  uint32_t baud{9600};
  int8_t uart_port{1};
};

}  // namespace openhvac_core
}  // namespace esphome
