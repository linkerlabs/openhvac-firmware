#pragma once

#include <cstdio>
#include "esphome/core/defines.h"
#ifdef USE_ESP32
#include <driver/gpio.h>
#include "esphome/core/gpio.h"
#include "esphome/core/hal.h"
#include "hardware_identity.h"
#include "status_led_manager.h"

namespace esphome {
namespace openhvac_core {

// The pin of ESPHome's `status_led:` (yaml/board, `openhvac_board_led`): the LED pin of the identified board. ESPHome
// calls setup() before App.setup(), so this is where the identity is read first. A board that is not listed has no LED
// pin: every call then does nothing. While StatusLedManager holds the pin (device_led_claim), ESPHome's writes are
// dropped, so its pattern and ours do not mix.
class BoardLedPin : public GPIOPin {
 public:
  void setup() override {
    device_identity().ensure_resolved();
    this->pin_ = device_identity().get_led_pin();
    if (this->pin_ == NO_PIN) return;
    gpio_config_t conf{};
    conf.pin_bit_mask = 1ULL << this->pin_;
    conf.mode = GPIO_MODE_OUTPUT;
    conf.pull_up_en = GPIO_PULLUP_DISABLE;
    conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
    conf.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&conf);
  }
  void pin_mode(gpio::Flags flags) override {}  // always an output
  gpio::Flags get_flags() const override { return gpio::FLAG_OUTPUT; }
  bool digital_read() override {
    return this->pin_ != NO_PIN && gpio_get_level(static_cast<gpio_num_t>(this->pin_)) != 0;
  }
  void digital_write(bool value) override {
    if (this->pin_ == NO_PIN || device_led_claim().is_held(millis())) return;
    gpio_set_level(static_cast<gpio_num_t>(this->pin_), value ? 1 : 0);
  }
  size_t dump_summary(char *buffer, size_t len) const override {
    if (this->pin_ == NO_PIN) return snprintf(buffer, len, "none (board not listed)");
    return snprintf(buffer, len, "GPIO%d (board table)", this->pin_);
  }

 protected:
  int pin_{NO_PIN};
};

}  // namespace openhvac_core
}  // namespace esphome
#endif  // USE_ESP32
