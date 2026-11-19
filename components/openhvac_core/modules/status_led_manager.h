#pragma once

#include <cstdint>
#include "system_lifecycle.h"

namespace esphome {
namespace openhvac_core {

enum class LedPattern : uint8_t {
  OFF = 0,
  SOLID_ON,
  OTA_TRIAL_DOUBLE_PULSE,
  HARDWARE_FAULT_BLIP
};

/**
 * @brief High-Reliability Status LED Manager.
 *
 * Implements non-intrusive physical hardware indication on GPIO2.
 * Strictly respects and yields to ESPHome's native status_led component during
 * Wi-Fi connection / reconnection phases, only intervening once Wi-Fi is
 * established to indicate OTA trial qualification (30s probation window)
 * and operational health.
 */
class StatusLedManager {
 public:
  StatusLedManager() = default;

  // Initialize pin & polarity
  void setup(int pin, bool inverted = false);

  // Pure algorithmic pattern evaluator (Functional Core, 100% host unit-testable)
  static bool evaluate_pattern(LedPattern pattern, uint32_t now_ms);

  // Periodic loop update: observes Wi-Fi connection and drives LED only when Wi-Fi is connected
  void update(uint32_t now_ms, bool is_wifi_connected, LifecycleState lifecycle_state, bool is_hardware_safe = true);

  // Status accessors
  LedPattern get_active_pattern() const { return this->active_pattern_; }
  bool is_active() const { return this->pin_ >= 0; }
  int get_pin() const { return this->pin_; }
  bool is_inverted() const { return this->inverted_; }

 private:
  int pin_{-1};
  bool inverted_{false};
  int8_t last_written_{-1};
  LedPattern active_pattern_{LedPattern::OFF};
};

}  // namespace openhvac_core
}  // namespace esphome
