#pragma once

#include <cstdint>

// ==============================================================================
// OpenHVAC Hardware Abstraction Layer (HAL)
// Preprocessed at compile-time to decouple core business logic from framework
// APIs (ESP-IDF native drivers vs Arduino core vs Mock testing environment).
// ==============================================================================

#if defined(USE_ESP_IDF)

#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

inline void openhvac_gpio_set_output(int pin) {
  if (pin >= 0) {
    gpio_set_direction(static_cast<gpio_num_t>(pin), GPIO_MODE_OUTPUT);
  }
}

inline void openhvac_gpio_set_input(int pin) {
  if (pin >= 0) {
    gpio_set_direction(static_cast<gpio_num_t>(pin), GPIO_MODE_INPUT);
  }
}

inline void openhvac_gpio_set_input_pullup(int pin) {
  if (pin >= 0) {
    gpio_set_direction(static_cast<gpio_num_t>(pin), GPIO_MODE_INPUT);
    gpio_set_pull_mode(static_cast<gpio_num_t>(pin), GPIO_PULLUP_ONLY);
  }
}

inline bool openhvac_gpio_read(int pin) {
  if (pin >= 0) {
    return gpio_get_level(static_cast<gpio_num_t>(pin)) != 0;
  }
  return false;
}

inline void openhvac_gpio_write(int pin, bool level) {
  if (pin >= 0) {
    gpio_set_level(static_cast<gpio_num_t>(pin), level ? 1 : 0);
  }
}

inline void openhvac_delay_ms(uint32_t ms) {
  vTaskDelay(pdMS_TO_TICKS(ms));
}

inline uint32_t openhvac_adc_sample_mv(int pin) {
  if (pin < 0) {
    return 3300;
  }
  adc_unit_t unit;
  adc_channel_t chan;
  if (adc_oneshot_io_to_channel(pin, &unit, &chan) != ESP_OK) {
    return 3300;
  }
  adc_oneshot_unit_init_cfg_t init_config = {};
  init_config.unit_id = unit;
  init_config.ulp_mode = ADC_ULP_MODE_DISABLE;
  adc_oneshot_unit_handle_t adc_handle;
  if (adc_oneshot_new_unit(&init_config, &adc_handle) != ESP_OK) {
    return 3300;
  }
  adc_oneshot_chan_cfg_t chan_config = {};
  chan_config.atten = ADC_ATTEN_DB_12;
  chan_config.bitwidth = ADC_BITWIDTH_DEFAULT;
  adc_oneshot_config_channel(adc_handle, chan, &chan_config);

  adc_cali_handle_t cali_handle = nullptr;
  bool calibrated = false;

#if defined(ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED) && ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
  adc_cali_line_fitting_config_t cali_config = {};
  cali_config.unit_id = unit;
  cali_config.atten = ADC_ATTEN_DB_12;
  cali_config.bitwidth = ADC_BITWIDTH_DEFAULT;
  if (adc_cali_create_scheme_line_fitting(&cali_config, &cali_handle) == ESP_OK) {
    calibrated = true;
  }
#elif defined(ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED) && ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
  adc_cali_curve_fitting_config_t cali_config = {};
  cali_config.unit_id = unit;
  cali_config.chan = chan;
  cali_config.atten = ADC_ATTEN_DB_12;
  cali_config.bitwidth = ADC_BITWIDTH_DEFAULT;
  if (adc_cali_create_scheme_curve_fitting(&cali_config, &cali_handle) == ESP_OK) {
    calibrated = true;
  }
#endif

  int raw = 0;
  uint32_t mv = 3300;
  if (adc_oneshot_read(adc_handle, chan, &raw) == ESP_OK) {
    if (calibrated && cali_handle != nullptr) {
      int cal_mv = 0;
      if (adc_cali_raw_to_voltage(cali_handle, raw, &cal_mv) == ESP_OK) {
        mv = (cal_mv > 0) ? static_cast<uint32_t>(cal_mv) : 0;
      } else {
        mv = (static_cast<uint32_t>(raw) * 3300) / 4095;
      }
    } else {
      mv = (static_cast<uint32_t>(raw) * 3300) / 4095;
    }
  }

  if (calibrated && cali_handle != nullptr) {
#if defined(ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED) && ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    adc_cali_delete_scheme_line_fitting(cali_handle);
#elif defined(ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED) && ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_delete_scheme_curve_fitting(cali_handle);
#endif
  }

  adc_oneshot_del_unit(adc_handle);
  return mv;
}

#elif defined(USE_ARDUINO)

#include <Arduino.h>

inline void openhvac_gpio_set_output(int pin) {
  if (pin >= 0) {
    pinMode(pin, OUTPUT);
  }
}

inline void openhvac_gpio_set_input(int pin) {
  if (pin >= 0) {
    pinMode(pin, INPUT);
  }
}

inline void openhvac_gpio_set_input_pullup(int pin) {
  if (pin >= 0) {
    pinMode(pin, INPUT_PULLUP);
  }
}

inline bool openhvac_gpio_read(int pin) {
  if (pin >= 0) {
    return digitalRead(pin) != LOW;
  }
  return false;
}

inline void openhvac_gpio_write(int pin, bool level) {
  if (pin >= 0) {
    digitalWrite(pin, level ? HIGH : LOW);
  }
}

inline void openhvac_delay_ms(uint32_t ms) {
  delay(ms);
}

inline uint32_t openhvac_adc_sample_mv(int pin) {
  if (pin < 0) {
    return 3300;
  }
  return analogReadMilliVolts(pin);
}

#else

// Mock fallback for native host compilation or test runners
inline void openhvac_gpio_set_output(int pin) {}
inline void openhvac_gpio_set_input(int pin) {}
inline void openhvac_gpio_set_input_pullup(int pin) {}
inline bool openhvac_gpio_read(int pin) { return false; }
inline void openhvac_gpio_write(int pin, bool level) {}
inline void openhvac_delay_ms(uint32_t ms) {}
inline uint32_t openhvac_adc_sample_mv(int pin) { return 3300; }

#endif

#if defined(USE_ESP32)
#define OPENHVAC_RTC_ATTR RTC_NOINIT_ATTR
#else
#define OPENHVAC_RTC_ATTR
#endif
