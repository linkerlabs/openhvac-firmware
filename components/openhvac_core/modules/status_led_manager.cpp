#include "status_led_manager.h"
#include "../openhvac_hal.h"

namespace esphome {
namespace openhvac_core {

void StatusLedManager::setup(int pin, bool inverted) {
  this->pin_ = pin;
  this->inverted_ = inverted;
  this->last_written_ = -1;
  this->active_pattern_ = LedPattern::OFF;

  if (this->pin_ >= 0) {
    openhvac_gpio_set_output(this->pin_);
  }
}

bool StatusLedManager::evaluate_pattern(LedPattern pattern, uint32_t now_ms) {
  switch (pattern) {
    case LedPattern::SOLID_ON:
      return true;

    case LedPattern::OTA_TRIAL_DOUBLE_PULSE: {
      uint32_t phase = now_ms % 1000;
      // Rapid double-pulse: 100ms ON, 100ms OFF, 100ms ON, 700ms OFF
      return (phase < 100) || (phase >= 200 && phase < 300);
    }

    case LedPattern::HARDWARE_FAULT_BLIP: {
      uint32_t phase = now_ms % 1000;
      // Warning blip: 100ms ON, 900ms OFF
      return (phase < 100);
    }

    case LedPattern::OFF:
    default:
      return false;
  }
}

void StatusLedManager::update(uint32_t now_ms, bool is_wifi_connected,
                              LifecycleState lifecycle_state, bool is_hardware_safe) {
  if (this->pin_ < 0) {
    return;
  }

  // 1. If Wi-Fi is NOT connected, ESPHome's native StatusLED actively owns the pin.
  // We strictly yield and do not write to the pin to avoid pin-fighting or hijacking Wi-Fi feedback.
  if (!is_wifi_connected) {
    this->active_pattern_ = LedPattern::OFF;
    this->last_written_ = -1;
    return;
  }

  // 2. Wi-Fi IS connected: ESPHome's StatusLED called disable_loop() and yielded the pin.
  // Select the appropriate operational pattern based on hardware and lifecycle state:
  LedPattern target_pattern;
  if (!is_hardware_safe) {
    target_pattern = LedPattern::HARDWARE_FAULT_BLIP;
  } else if (lifecycle_state == LifecycleState::TRIAL_QUALIFYING) {
    target_pattern = LedPattern::OTA_TRIAL_DOUBLE_PULSE;
  } else {
    // Sealed and healthy operational steady state
    target_pattern = LedPattern::SOLID_ON;
  }

  this->active_pattern_ = target_pattern;
  bool is_on = evaluate_pattern(target_pattern, now_ms);
  bool level = this->inverted_ ? !is_on : is_on;
  int8_t level_int = level ? 1 : 0;

  if (level_int != this->last_written_) {
    openhvac_gpio_write(this->pin_, level);
    this->last_written_ = level_int;
  }
}

}  // namespace openhvac_core
}  // namespace esphome
