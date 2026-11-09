#include "factory_calibration.h"
#include "openhvac_hal.h"
#include "factory_nvs.h"
#include <cstdio>

#ifdef USE_ESP32
#include "driver/gpio.h"
#endif

namespace esphome {
namespace openhvac_core {

bool FactoryCalibration::evaluate_trigger_window(uint8_t boot_pin, int status_led_pin) {
  openhvac_gpio_set_input(boot_pin);

#ifdef USE_ESP_IDF
  gpio_set_pull_mode(static_cast<gpio_num_t>(boot_pin), GPIO_PULLUP_ONLY);
#elif defined(USE_ARDUINO)
  pinMode(boot_pin, INPUT_PULLUP);
#endif

  if (status_led_pin >= 0) {
    openhvac_gpio_set_output(status_led_pin);
  }

  uint32_t elapsed_ms = 0;
  uint32_t continuous_low_ms = 0;
  bool led_toggle = false;

  while (elapsed_ms < cal_constants::WINDOW_DURATION_MS) {
    bool is_low = false;
#ifdef USE_ESP_IDF
    is_low = (gpio_get_level(static_cast<gpio_num_t>(boot_pin)) == 0);
#elif defined(USE_ARDUINO)
    is_low = (digitalRead(boot_pin) == LOW);
#endif

    if (is_low) {
      continuous_low_ms += cal_constants::SAMPLE_INTERVAL_MS;
      if (continuous_low_ms >= cal_constants::HOLD_REQUIRED_MS) {
        if (status_led_pin >= 0) {
          openhvac_gpio_write(status_led_pin, true);
        }
        return true;
      }
    } else {
      continuous_low_ms = 0;
    }

    if (status_led_pin >= 0 && (elapsed_ms % 60) == 0) {
      led_toggle = !led_toggle;
      openhvac_gpio_write(status_led_pin, led_toggle);
    }

    openhvac_delay_ms(cal_constants::SAMPLE_INTERVAL_MS);
    elapsed_ms += cal_constants::SAMPLE_INTERVAL_MS;
  }

  if (status_led_pin >= 0) {
    openhvac_gpio_write(status_led_pin, false);
  }

  return false;
}

CalibrationResult FactoryCalibration::execute_self_calibration(const BoardProfile *hw, int status_led_pin) {
  CalibrationResult res{};
  res.executed = true;

  if (hw == nullptr || hw->adc_pin == 0xFF) {
    res.success = false;
    res.status_msg = "Invalid hardware profile or missing ADC pin";
    fputs("[CAL:FAIL] Invalid hardware profile or missing ADC pin.\n", stdout);
    fflush(stdout);
    return res;
  }

  uint16_t target_v_mv = (hw->power_target == PowerSenseTarget::BUCK_RAIL_3V3) ? 3300 : 12000;
  res.target_voltage_mv = target_v_mv;

  // Oversample ADC across several AC cycles to filter out power supply switching ripple
  uint32_t sum_mv = 0;
  for (uint16_t i = 0; i < cal_constants::CALIBRATION_SAMPLES; i++) {
    sum_mv += openhvac_adc_sample_mv(hw->adc_pin);
    openhvac_delay_ms(2);
  }
  uint32_t avg_pin_mv = sum_mv / cal_constants::CALIBRATION_SAMPLES;
  res.measured_raw_mv = avg_pin_mv;

  if (avg_pin_mv < 200) {
    res.success = false;
    res.status_msg = "ADC voltage too low (rail unpowered / disconnected)";
    char err_buf[96];
    snprintf(err_buf, sizeof(err_buf), "[CAL:FAIL] Pin voltage too low (%u mV < 200 mV). Line unpowered!\n",
             static_cast<unsigned int>(avg_pin_mv));
    fputs(err_buf, stdout);
    fflush(stdout);
    return res;
  }

  // Calculate actual divider ratio in milli-units: (V_target * 1000) / V_pin
  uint32_t div_milli = (static_cast<uint64_t>(target_v_mv) * 1000ULL) / avg_pin_mv;
  if (div_milli < 500 || div_milli > 25000) {
    res.success = false;
    res.status_msg = "Calculated divider out of acceptable range (0.5x - 25.0x)";
    char err_buf[96];
    snprintf(err_buf, sizeof(err_buf), "[CAL:FAIL] Divider ratio %.3f out of bounds (0.5 - 25.0)!\n",
             div_milli / 1000.0f);
    fputs(err_buf, stdout);
    fflush(stdout);
    return res;
  }

  res.cal_divider_milli = static_cast<uint16_t>(div_milli);
  res.cal_divider = static_cast<float>(div_milli) / 1000.0f;

  if (FactoryNVS::write_cal_divider(res.cal_divider_milli)) {
    res.success = true;
    res.status_msg = "Calibrated and committed to NVS";
    char log_buf[140];
    snprintf(log_buf, sizeof(log_buf),
             "[CAL:PASS] Target=%u mV | MeasuredPin=%u mV | CalDivider=%.3f (Committed to factory_cal)\n",
             static_cast<unsigned int>(res.target_voltage_mv),
             static_cast<unsigned int>(res.measured_raw_mv),
             res.cal_divider);
    fputs(log_buf, stdout);
    fflush(stdout);

    // Visual Pass Indication: 3 rapid LED flashes then solid ON
    if (status_led_pin >= 0) {
      for (int i = 0; i < 3; i++) {
        openhvac_gpio_write(status_led_pin, true);
        openhvac_delay_ms(80);
        openhvac_gpio_write(status_led_pin, false);
        openhvac_delay_ms(80);
      }
      openhvac_gpio_write(status_led_pin, true);
    }
  } else {
    res.success = false;
    res.status_msg = "Failed to commit calibration to NVS partition";
    fputs("[CAL:FAIL] Flash NVS write failed!\n", stdout);
    fflush(stdout);
  }

  return res;
}

}  // namespace openhvac_core
}  // namespace esphome
