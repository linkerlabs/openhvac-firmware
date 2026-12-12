#include "esphome/core/defines.h"
#include "provisioning_guard.h"
#include <cstdio>
#ifdef USE_ESP32
#include "esphome/core/application.h"
#endif
#include "openhvac_hal.h"
#include "../lifecycle/system_lifecycle.h"
#include "factory_calibration.h"

#if defined(USE_WIFI)
#include "esphome/components/wifi/wifi_component.h"
#endif

namespace esphome {
namespace openhvac_core {

RadioMode ProvisioningGuard::evaluate_boot_window(int status_led_pin, RadioMode current_mode) {
#ifdef USE_ESP32
  // 1. Check 3-reboot failsafe (Recovery Override)
  if (SystemLifecycle::is_rtc_recovery_override()) {
    fputs("\n"
"======================================================================\n"
" [SAFE RECOVERY] 3+ CONSECUTIVE UNSTABLE REBOOTS DETECTED!\n"
" Failsafe override active: Forcing Wi-Fi ON (Factory window skipped).\n"
" Device is accessible via Home Assistant / Fallback Captive Portal.\n"
"======================================================================\n\n", stdout);
    fflush(stdout);
    return RadioMode::RECOVERY_OVERRIDE;
  }

  // 2. If not in recovery override, evaluate the BOOT pin window (500ms window, 300ms hold)
  if (current_mode != RadioMode::RECOVERY_OVERRIDE) {
    if (FactoryCalibration::evaluate_trigger_window(cal_constants::BOOT_PIN, status_led_pin)) {
      fputs("\n"
"======================================================================\n"
" [FACTORY CALIBRATION] BOOT PIN TRIGGER CONFIRMED!\n"
" Inhibiting Wi-Fi stack: ZERO RF TRANSMISSION.\n"
" Entering autonomous on-device self-calibration...\n"
"======================================================================\n\n", stdout);
      fflush(stdout);

#if defined(USE_WIFI)
      if (wifi::global_wifi_component != nullptr) {
        wifi::global_wifi_component->disable();
      }
#endif
      return RadioMode::NO_RADIO_CAL;
    }
  }
#endif
  return current_mode;
}

void ProvisioningGuard::halt_if_unprovisioned(bool is_provisioned, int status_led_pin) {
#ifdef USE_ESP32
  if (is_provisioned) {
    return;
  }

  fputs("\n"
"======================================================================\n"
" [CRITICAL ERROR] UNPROVISIONED SILICON DETECTED!\n"
" Neither eFuse (BLK3) nor the factory_data partition holds a valid\n"
" board identity. Hardware profile is unknown. System halted to\n"
" protect hardware.\n"
"\n"
" ACTION REQUIRED:\n"
"   Flash the factory_data partition before booting:\n"
"   Self-built board (see docs/guides/diy-guide.md):\n"
"     python build.py --factory-data rev1.0\n"
"     python -m esptool --chip esp32 --port <port> write_flash 0x3ff000 diy/openhvac-diy-rev1.0.factory_data.bin\n"
"======================================================================\n\n", stdout);
  fflush(stdout);

  uint8_t halt_led = (status_led_pin >= 0) ? static_cast<uint8_t>(status_led_pin) : 2;
  openhvac_gpio_set_output(halt_led);

  while (true) {
    for (int i = 0; i < 25; i++) {
      openhvac_gpio_write(halt_led, true);
      openhvac_delay_ms(100);
      openhvac_gpio_write(halt_led, false);
      openhvac_delay_ms(100);
      App.feed_wdt();
    }
    fputs("[HALT] System waiting for Factory Data provisioning at partition 0x3ff000...\n", stdout);
    fflush(stdout);
  }
#endif
}

}  // namespace openhvac_core
}  // namespace esphome
