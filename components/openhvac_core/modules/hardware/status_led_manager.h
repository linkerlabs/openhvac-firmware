#pragma once

#include <cstdint>

namespace esphome {
namespace openhvac_core {

enum class StatusLedMode : uint8_t {
  OFF = 0,
  HEALTHY,         // Option A: Telecom Avionics Micro-Strobe (40ms ON / 2960ms OFF every 3000ms)
  OTA_TRIAL,       // Post-OTA probation double-pulse (100ms ON, 100ms OFF, 100ms ON, 700ms OFF)
  HARDWARE_FAULT,  // Warning blip (100ms ON, 900ms OFF)
  BUS_FAULT,       // Active bus error (triple blip: 50ms ON, 100ms OFF, 50ms ON, 100ms OFF, 50ms ON, 650ms OFF)
  SOLID_ON         // Continuous ON (legacy / calibration override)
};

/**
 * @brief High-Reliability Status LED Manager (Priority Arbiter Pattern).
 *
 * Implements non-intrusive physical hardware indication on the board's LED pin (board_variants.h).
 * Decoupled from all domain modules; arbitrates indicator states via
 * deterministic priority levels:
 *   Priority 0 (Gate):    Wi-Fi Disconnected -> Yield to native ESPHome status_led (OFF)
 *   Priority 1 (Highest): Hardware Fault -> Warning Blip
 *   Priority 2:           OTA Probation Trial -> Double Pulse
 *   Priority 3 (Default): Operational Health -> Telecom Avionics Micro-Strobe
 */
class StatusLedManager {
 public:
  StatusLedManager() = default;

  // Initialize pin & polarity
  void setup(int pin, bool inverted = false);

  // Priority Arbiter State Latches
  void set_wifi_connected(bool connected) { this->wifi_connected_ = connected; }
  void set_hardware_fault(bool in_fault) { this->hardware_fault_ = in_fault; }
  void set_bus_fault(bool in_fault) { this->bus_fault_ = in_fault; }
  void set_ota_trial(bool in_trial) { this->ota_trial_ = in_trial; }

  // HVAC RX activity indicator (emits a subtle 20ms micro-wink on valid frame)
  void trigger_activity_wink(uint32_t now_ms) { this->last_wink_ms_ = now_ms; }

  // Manual mode override for factory jig / diagnostics
  void set_mode_override(StatusLedMode mode) { this->override_mode_ = static_cast<int8_t>(mode); }
  void clear_mode_override() { this->override_mode_ = -1; }

  // State inspection accessors
  bool is_wifi_connected() const { return this->wifi_connected_; }
  bool is_hardware_fault() const { return this->hardware_fault_; }
  bool is_bus_fault() const { return this->bus_fault_; }
  bool is_ota_trial() const { return this->ota_trial_; }
  StatusLedMode get_active_mode() const { return this->active_mode_; }
  bool is_active() const { return this->pin_ >= 0; }
  int get_pin() const { return this->pin_; }
  bool is_inverted() const { return this->inverted_; }

  // Deterministic priority resolver
  StatusLedMode resolve_active_mode() const;

  // Pure algorithmic pattern evaluator (Functional Core, 100% host unit-testable)
  static bool evaluate_pattern(StatusLedMode mode, uint32_t now_ms);

  // Periodic loop tick: resolves priority and updates pin if level changed
  void tick(uint32_t now_ms);

 private:
  int pin_{-1};
  bool inverted_{false};
  bool wifi_connected_{false};
  bool hardware_fault_{false};
  bool bus_fault_{false};
  bool ota_trial_{false};
  uint32_t last_wink_ms_{0};
  int8_t override_mode_{-1};
  int8_t last_written_{-1};
  StatusLedMode active_mode_{StatusLedMode::OFF};
};

}  // namespace openhvac_core
}  // namespace esphome
