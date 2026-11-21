#pragma once

#include <cstdint>
#include <cstddef>
#include <cstring>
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

enum class OpenHvacEventType : uint8_t {
  OTA_ROLLBACK,
  FLASH_STABILITY_SEALED,
  POWER_FAULT_TRIGGERED,
  POWER_FAULT_CLEARED,
  BUS_DISCONNECTED,
  BUS_CONNECTED,
  POLARITY_INVERTED,
  PROFILE_MISMATCH,
};

inline const char *openhvac_event_type_to_str(OpenHvacEventType type) {
  switch (type) {
    case OpenHvacEventType::OTA_ROLLBACK:           return "ota_rollback";
    case OpenHvacEventType::FLASH_STABILITY_SEALED: return "flash_stability_sealed";
    case OpenHvacEventType::POWER_FAULT_TRIGGERED:  return "power_fault_triggered";
    case OpenHvacEventType::POWER_FAULT_CLEARED:    return "power_fault_cleared";
    case OpenHvacEventType::BUS_DISCONNECTED:       return "bus_disconnected";
    case OpenHvacEventType::BUS_CONNECTED:          return "bus_connected";
    case OpenHvacEventType::POLARITY_INVERTED:      return "polarity_inverted";
    case OpenHvacEventType::PROFILE_MISMATCH:       return "profile_mismatch";
    default:                                        return "unknown";
  }
}

// Canonical Home Assistant event namespace identifiers
static constexpr const char *HA_EVENT_PREFIX = "esphome.";
static constexpr const char *HA_OPENHVAC_EVENT_TAG = "openhvac_event";
static constexpr const char *HA_OPENHVAC_EVENT_NAME = "esphome.openhvac_event";

// ==============================================================================
// 2. Domain Event Payloads (POD Structs - Zero Heap Allocations)
// ==============================================================================

/**
 * Emitted when bootloader rolls back an invalid/crashing trial slot.
 */
struct OtaRollbackEvent {
  const char *failed_slot{"ota_1"};
  const char *failed_ver{"unknown"};
  const char *reverted_slot{"ota_0"};
  const char *reason{"bootloop_detected"};
  uint32_t rollback_count{0};
};

/**
 * Emitted when power rail integrity drops below safe margin or recovers.
 */
struct PowerFaultEvent {
  bool        in_fault{false};
  int32_t     dip_mv{0};
  uint32_t    supply_mv{0};
  const char *reason{"nominal"};

  bool operator==(const PowerFaultEvent &other) const {
    if (this->in_fault != other.in_fault) {
      return false;
    }
    if (this->reason == other.reason) {
      return true;
    }
    if (this->reason != nullptr && other.reason != nullptr) {
      return strcmp(this->reason, other.reason) == 0;
    }
    return false;
  }
  bool operator!=(const PowerFaultEvent &other) const {
    return !(*this == other);
  }
};

/**
 * Emitted when HVAC bus link connectivity changes.
 */
struct BusLinkEvent {
  bool        is_connected{false};
  bool        polarity_inverted{false};
  const char *reason{"active"};
  const char *bus_status{"synced"};
};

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
using BusLinkCallback            = std::function<void(const BusLinkEvent &event)>;
using HvacOnlineCallback         = std::function<void(const HvacOnlineEvent &event)>;
using WifiConnectedCallback      = std::function<void(const WifiConnectedEvent &event)>;
using StabilityQualifiedCallback = std::function<void(const StabilityQualifiedEvent &event)>;

// Low-overhead C function pointer delegates (for zero-heap contexts / ISR / HAL)
using BusFrameCallbackFn         = void (*)(const BusFrameEvent &event, void *context);
using HvacOnlineCallbackFn       = void (*)(const HvacOnlineEvent &event, void *context);

}  // namespace openhvac_core
}  // namespace esphome
