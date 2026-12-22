#include "fault_climate.h"

#include "../openhvac_core/modules/utils/timer_math.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"

namespace esphome {
namespace openhvac_fault_climate {

static const char *const TAG = "FAULT_HVAC";
static constexpr uint32_t REPORT_EVERY_MS = 10000;

void FaultClimate::report_(const char *what) {
  ESP_LOGW(TAG, "%s setup=%u loop=%u update=%u timer=%u control=%u up_s=%u", what, (unsigned) this->n_setup_,
           (unsigned) this->n_loop_, (unsigned) this->n_update_, (unsigned) this->n_timer_,
           (unsigned) this->n_control_, (unsigned) (millis() / 1000));
}

void FaultClimate::spin_(const char *where) {
  this->report_(where);
  // No yield, no delay: only the task watchdog ends this. Volatile keeps the optimiser from removing it.
  for (volatile uint32_t i = 0;; i++) {
  }
}

void FaultClimate::setup() {
  this->n_setup_++;
  this->mode = climate::CLIMATE_MODE_OFF;
  this->target_temperature = 21.0f;
  this->current_temperature = 20.0f;
  this->pref_ = global_preferences->make_preference<float>(this->get_object_id_hash() ^ 0xFA17u);
  this->report_("setup");
  if (this->mode_ == FaultMode::HANG_TIMER) {
    this->set_interval("fault_timer", 1000, [this]() {
      this->n_timer_++;
      if (schedule::timer_should_hang(this->mode_, millis()))
        this->spin_("timer hang");
    });
  }
}

void FaultClimate::loop() {
  this->n_loop_++;
  const uint32_t now = millis();
  if (openhvac_core::has_elapsed(now, this->last_report_ms_, REPORT_EVERY_MS)) {
    this->last_report_ms_ = now;
    this->report_("alive");
  }
  if (schedule::loop_should_hang(this->mode_, now))
    this->spin_("loop hang");
}

void FaultClimate::update() {
  this->n_update_++;
  this->publish_state();
}

void FaultClimate::control(const climate::ClimateCall &call) {
  this->n_control_++;
  if (call.get_mode().has_value())
    this->mode = *call.get_mode();
  if (call.get_target_temperature().has_value())
    this->target_temperature = *call.get_target_temperature();
  // Like cn105::control(): persist the setpoint on every accepted command.
  float saved = this->target_temperature;
  this->pref_.save(&saved);
  this->report_("control");
  this->publish_state();
}

climate::ClimateTraits FaultClimate::traits() {
  climate::ClimateTraits traits;
  traits.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE);
  traits.set_supported_modes({climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_HEAT, climate::CLIMATE_MODE_COOL});
  traits.set_visual_min_temperature(16.0f);
  traits.set_visual_max_temperature(30.0f);
  traits.set_visual_temperature_step(1.0f);
  return traits;
}

}  // namespace openhvac_fault_climate
}  // namespace esphome
