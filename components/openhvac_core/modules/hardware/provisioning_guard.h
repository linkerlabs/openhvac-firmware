#pragma once

#include <cstdint>
#include "../../openhvac_config.h"
#include "factory_calibration.h"

namespace esphome {
namespace openhvac_core {

class ProvisioningGuard {
 public:
  /**
   * Evaluates early failsafe reboot counters and the 500ms BOOT pin window.
   * If BOOT pin is held, disables the Wi-Fi radio and returns RadioMode::NO_RADIO_CAL.
   * If 3+ consecutive unstable reboots occurred, forces Wi-Fi ON (Recovery Override).
   */
  static RadioMode evaluate_boot_window(int status_led_pin, RadioMode current_mode);

  /**
   * Evaluates silicon identity OTP / NVS. If silicon is unprovisioned,
   * emits diagnostic recovery instructions over UART0 and halts execution in an
   * infinite safe-blink loop to protect physical hardware.
   */
  static void halt_if_unprovisioned(int status_led_pin);
};

}  // namespace openhvac_core
}  // namespace esphome
