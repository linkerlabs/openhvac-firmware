#include "status_led_manager.h"
#include "openhvac_hal.h"

namespace esphome {
namespace openhvac_core {

void StatusLedManager::setup(int pin, bool inverted) {
  this->pin_ = pin;
  this->inverted_ = inverted;
  this->last_written_ = -1;
  this->wifi_connected_ = false;
  this->no_radio_ = false;
  this->esphome_error_ = false;
  this->hardware_fault_ = false;
  this->bus_fault_ = false;
  this->ota_trial_ = false;
  this->last_wink_ms_ = 0;
  this->override_mode_ = -1;
  this->active_mode_ = StatusLedMode::OFF;
  device_led_claim().release();

  if (this->pin_ >= 0) {
    openhvac_gpio_set_output(this->pin_);
  }
}

StatusLedMode StatusLedManager::resolve_active_mode() const {
  // Manual override takes absolute precedence (e.g. factory jig / hardware diagnostics)
  if (this->override_mode_ >= 0) {
    return static_cast<StatusLedMode>(this->override_mode_);
  }

  // Priority 0 (Gate): Wi-Fi offline -> flash while waiting. Two exceptions yield to ESPHome's status_led (OFF): the
  // no-radio calibration window (the LED keeps the calibration result) and an ESPHome error (its fast blink)
  if (!this->wifi_connected_) {
    return (this->no_radio_ || this->esphome_error_) ? StatusLedMode::OFF : StatusLedMode::WIFI_WAIT;
  }

  // Priority 1 (Highest Fault): Hardware voltage sag or board profile mismatch
  if (this->hardware_fault_) {
    return StatusLedMode::HARDWARE_FAULT;
  }

  // Priority 2 (Active Bus Error): Inverted polarity, severe framing noise, or protocol mismatch
  if (this->bus_fault_) {
    return StatusLedMode::BUS_FAULT;
  }

  // Priority 3 (Probation): Active post-OTA trial awaiting 30s stability qualification
  if (this->ota_trial_) {
    return StatusLedMode::OTA_TRIAL;
  }

  // Priority 4 (Default): Sealed healthy steady-state operation
  return StatusLedMode::HEALTHY;
}

bool StatusLedManager::evaluate_pattern(StatusLedMode mode, uint32_t now_ms) {
  switch (mode) {
    case StatusLedMode::SOLID_ON:
      return true;

    case StatusLedMode::HEALTHY: {
      // Option A "Telecom Avionics" Micro-Strobe: 40ms ON every 3000ms (1.3% duty cycle)
      uint32_t phase = now_ms % 3000;
      return phase < 40;
    }

    case StatusLedMode::OTA_TRIAL: {
      uint32_t phase = now_ms % 1000;
      // Rapid double-pulse: 100ms ON, 100ms OFF, 100ms ON, 700ms OFF
      return (phase < 100) || (phase >= 200 && phase < 300);
    }

    case StatusLedMode::HARDWARE_FAULT: {
      uint32_t phase = now_ms % 1000;
      // Warning blip: 100ms ON, 900ms OFF
      return (phase < 100);
    }

    case StatusLedMode::BUS_FAULT: {
      uint32_t phase = now_ms % 1000;
      // Triple blip: 50ms ON, 100ms OFF, 50ms ON, 100ms OFF, 50ms ON, 650ms OFF
      return (phase < 50) || (phase >= 150 && phase < 200) || (phase >= 300 && phase < 350);
    }

    case StatusLedMode::WIFI_WAIT:
      return now_ms % (2 * led_timings::WIFI_WAIT_HALF_MS) < led_timings::WIFI_WAIT_HALF_MS;

    case StatusLedMode::OFF:
    default:
      return false;
  }
}

void StatusLedManager::tick(uint32_t now_ms) {
  if (this->pin_ < 0) {
    return;
  }

  const StatusLedMode previous = this->active_mode_;
  this->active_mode_ = this->resolve_active_mode();

  if (this->active_mode_ == StatusLedMode::WIFI_WAIT) {
    device_led_claim().hold(now_ms);
  } else if (previous == StatusLedMode::WIFI_WAIT) {
    device_led_claim().release();
    this->last_written_ = -1;
    // ESPHome's status_led may be idle and write nothing: do not leave the LED lit
    if (this->active_mode_ == StatusLedMode::OFF) {
      openhvac_gpio_write(this->pin_, this->inverted_);
    }
  }

  // If yielding to native Wi-Fi status_led, reset last_written_ to release pin ownership
  if (this->active_mode_ == StatusLedMode::OFF) {
    this->last_written_ = -1;
    return;
  }

  bool is_on = evaluate_pattern(this->active_mode_, now_ms);

  // Option B: If in healthy steady state, an HVAC RX packet triggers a crisp micro-wink
  if (this->active_mode_ == StatusLedMode::HEALTHY && !has_elapsed(now_ms, this->last_wink_ms_, led_timings::RX_WINK_DURATION_MS)) {
    is_on = true;
  }

  bool level = this->inverted_ ? !is_on : is_on;
  int8_t level_int = level ? 1 : 0;

  // WIFI_WAIT writes on every tick: ESPHome may have written while the claim had run out
  if (level_int != this->last_written_ || this->active_mode_ == StatusLedMode::WIFI_WAIT) {
    openhvac_gpio_write(this->pin_, level);
    this->last_written_ = level_int;
  }
}

}  // namespace openhvac_core
}  // namespace esphome
