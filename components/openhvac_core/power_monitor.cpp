#include "power_monitor.h"
#include "esphome/core/hal.h"

#if defined(USE_ESP_IDF)
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#elif defined(USE_ARDUINO)
#include <Arduino.h>
#endif

namespace esphome {
namespace openhvac_core {

void PowerMonitor::init(const BoardProfile *hw) {
  this->hw_ = hw;
  if (this->hw_ != nullptr && this->hw_->adc_pin >= 0) {
#if defined(USE_ESP_IDF)
    gpio_set_direction((gpio_num_t) this->hw_->adc_pin, GPIO_MODE_INPUT);
#elif defined(USE_ARDUINO)
    pinMode(this->hw_->adc_pin, INPUT);
#endif
  }
}

float PowerMonitor::sample_voltage() {
#ifdef USE_ESP32
  if (this->hw_ == nullptr) {
    this->hw_ = &BoardResolver::get();
  }
#if defined(USE_ESP_IDF)
  uint32_t mv = 3300;
  if (this->hw_->adc_pin >= 0) {
    adc_unit_t unit;
    adc_channel_t chan;
    if (adc_oneshot_io_to_channel(this->hw_->adc_pin, &unit, &chan) == ESP_OK) {
      adc_oneshot_unit_init_cfg_t init_config = {};
      init_config.unit_id = unit;
      init_config.ulp_mode = ADC_ULP_MODE_DISABLE;
      adc_oneshot_unit_handle_t adc_handle;
      if (adc_oneshot_new_unit(&init_config, &adc_handle) == ESP_OK) {
        adc_oneshot_chan_cfg_t chan_config = {};
        chan_config.atten = ADC_ATTEN_DB_12;
        chan_config.bitwidth = ADC_BITWIDTH_DEFAULT;
        adc_oneshot_config_channel(adc_handle, chan, &chan_config);
        int raw = 0;
        if (adc_oneshot_read(adc_handle, chan, &raw) == ESP_OK) {
          mv = (static_cast<uint32_t>(raw) * 3300) / 4095;
        }
        adc_oneshot_del_unit(adc_handle);
      }
    }
  }
  this->last_voltage_ = (static_cast<float>(mv) * this->hw_->divider_ratio) / 1000.0f;
  return this->last_voltage_;
#elif defined(USE_ARDUINO)
  uint32_t mv = analogReadMilliVolts(this->hw_->adc_pin);
  this->last_voltage_ = (static_cast<float>(mv) * this->hw_->divider_ratio) / 1000.0f;
  return this->last_voltage_;
#else
  this->last_voltage_ = 3.3f;
  return this->last_voltage_;
#endif
#else
  this->last_voltage_ = 3.3f;
  return this->last_voltage_;
#endif
}

const char *PowerMonitor::get_health_summary() const {
  if (this->hw_ == nullptr) {
    return "Unknown";
  }
  float v = this->last_voltage_;
  if (v < 0.5f) {
    return "Disconnected / Unpowered";
  }
  if (v < this->hw_->min_operating_v) {
    return (this->hw_->power_target == PowerSenseTarget::BUCK_RAIL_3V3)
        ? "Brownout Risk (3.3V rail below 3.0V)"
        : "Undervoltage (HVAC line below 4.2V buck dropout)";
  }
  if (v > this->hw_->max_operating_v) {
    return (this->hw_->power_target == PowerSenseTarget::BUCK_RAIL_3V3)
        ? "Overvoltage (3.3V rail exceeds 3.6V limit)"
        : "Overvoltage (HVAC line exceeds 24.0V ceiling)";
  }
  return "Healthy";
}

bool PowerMonitor::is_fault() const {
  if (this->hw_ == nullptr) {
    return false;
  }
  float v = this->last_voltage_;
  return (v > 0.5f) && (v < this->hw_->min_operating_v || v > this->hw_->max_operating_v);
}

const char *PowerMonitor::get_target_name() const {
  return this->hw_ ? this->hw_->power_target_name : "Internal 3.3V Rail";
}

float PowerMonitor::get_divider() const {
  return this->hw_ ? this->hw_->divider_ratio : this->fallback_divider_;
}

}  // namespace openhvac_core
}  // namespace esphome
