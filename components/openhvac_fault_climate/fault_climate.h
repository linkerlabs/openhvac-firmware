#pragma once

// TEST ONLY. A climate that misbehaves on demand and counts every call ESPHome makes into it, so a fault test can prove
// whether a disabled (mark_failed) component is still being called. No UART, no protocol. Used by fault builds only.

#include "esphome/components/climate/climate.h"
#include "esphome/core/component.h"
#include "fault_schedule.h"

namespace esphome {
namespace openhvac_fault_climate {

class FaultClimate : public climate::Climate, public PollingComponent {
 public:
  void set_fault_mode(FaultMode mode) { this->mode_ = mode; }

  void setup() override;
  void loop() override;
  void update() override;
  void control(const climate::ClimateCall &call) override;
  climate::ClimateTraits traits() override;

 protected:
  [[noreturn]] void spin_(const char *where);
  void report_(const char *what);

  FaultMode mode_{FaultMode::HANG_EARLY};
  uint32_t n_setup_{0}, n_loop_{0}, n_update_{0}, n_timer_{0}, n_control_{0};
  uint32_t last_report_ms_{0};
  ESPPreferenceObject pref_;
};

}  // namespace openhvac_fault_climate
}  // namespace esphome
