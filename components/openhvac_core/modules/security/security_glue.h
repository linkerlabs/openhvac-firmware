#pragma once

// The ESPHome side of the two security rules. The decisions are pure and host tested (ota_lock.h, parse_ap_password() in
// modules/hardware/factory_data.h); these calls reach into the API server, the OTA server and the Wi-Fi component.

#include "ota_lock.h"

namespace esphome {
class ESPHomeOTAComponent;

namespace openhvac_core {

// Gives the setup hotspot the per-device WPA2 password of factory_data; without a valid block it stays open. Call in setup()
// before the Wi-Fi component is set up.
void apply_setup_ap_password();

// Puts the board's MAC suffix into the setup hotspot name (setup_ap_name.h). Call in setup() before the Wi-Fi component is set up.
void apply_setup_ap_name();

// Applies the OTA lock policy (ota_lock.h) to the native OTA component.
class OtaLockGuard {
 public:
  // Passed by the generated code (see __init__.py).
  void set_target(ESPHomeOTAComponent *ota) { this->target_ = ota; }
  // Locks before the OTA server listens: the API server (and with it the saved key) is set up after openhvac_core.
  void setup() { this->apply(false); }
  // Every tick, also in Safe Recovery. The first one replaces the password drawn in setup(), where the radio (the hardware
  // RNG's entropy source) was still off.
  void loop() {
    this->apply(!this->password_refreshed_);
    this->password_refreshed_ = true;
  }

 private:
  // `fresh` draws a new password even if already locked.
  void apply(bool fresh);

  ESPHomeOTAComponent *target_{nullptr};
  OtaLock lock_;
  bool password_refreshed_{false};
};

}  // namespace openhvac_core
}  // namespace esphome
