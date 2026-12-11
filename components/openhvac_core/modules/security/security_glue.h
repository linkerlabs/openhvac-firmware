#pragma once

// The ESPHome side of the OTA lock rule. The decision is pure and host tested (ota_lock.h); this call reaches into the API server and the OTA server. The setup hotspot (name, password) is modules/setup/setup_hotspot.h.

#include "ota_lock.h"

namespace esphome {
class ESPHomeOTAComponent;

namespace openhvac_core {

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
