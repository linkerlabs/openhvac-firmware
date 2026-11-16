#pragma once

#include <cstdint>
#include <cstddef>
#include <functional>

namespace esphome {
namespace openhvac_core {

// ==============================================================================
// 1. Domain Event Enums
// ==============================================================================

enum class BusDirection : uint8_t {
  TX = 0,
  RX = 1
};

inline const char *bus_direction_str(BusDirection dir) {
  return (dir == BusDirection::TX) ? "TX ->" : "RX <-";
}

// ==============================================================================
// 2. Domain Event Payloads (POD Structs - Zero Heap Allocations)
// ==============================================================================

/**
 * Emitted by BusMonitor whenever a raw UART packet is snooped on TX or RX lines.
 */
struct BusFrameEvent {
  uint32_t     timestamp_ms{0};
  BusDirection dir{BusDirection::RX};
  const uint8_t *data{nullptr};
  size_t       len{0};
};

/**
 * Emitted once when valid bi-directional HVAC communication is first confirmed.
 */
struct HvacOnlineEvent {
  uint32_t boot_latency_ms{0};
  int      uart_port{1};
  uint8_t  sync_byte{0};
};

/**
 * Emitted when the Wi-Fi station connects and obtains an IPv4 lease.
 */
struct WifiConnectedEvent {
  uint32_t assoc_time_ms{0};
  int8_t   rssi{0};
  uint16_t v_post_rf_mv{0};
  int16_t  v_max_dip_mv{0};
};

/**
 * Emitted when the firmware achieves 30 seconds of stable, fault-free execution.
 */
struct StabilityQualifiedEvent {
  uint32_t uptime_ms{0};
  const char *active_slot{"ota_0"};
};

// ==============================================================================
// 3. Callback Handler Type Aliases
// ==============================================================================

// Idiomatic C++ functional delegates (used by Core coordinator & peer listeners)
using BusFrameCallback           = std::function<void(const BusFrameEvent &event)>;
using HvacOnlineCallback         = std::function<void(const HvacOnlineEvent &event)>;
using WifiConnectedCallback      = std::function<void(const WifiConnectedEvent &event)>;
using StabilityQualifiedCallback = std::function<void(const StabilityQualifiedEvent &event)>;

// Low-overhead C function pointer delegates (for zero-heap contexts / ISR / HAL)
using BusFrameCallbackFn         = void (*)(const BusFrameEvent &event, void *context);
using HvacOnlineCallbackFn       = void (*)(const HvacOnlineEvent &event, void *context);

}  // namespace openhvac_core
}  // namespace esphome
