#pragma once

#include "esphome/core/defines.h"
#include <cstdint>

namespace esphome {
namespace openhvac_core {

enum class FaultType : uint8_t {
  NONE = 0,
  BOOT_PANIC,         // Profile 1: Early abort/NULL ptr in setup()
  TWDT_FREEZE,        // Profile 2: Infinite loop blocking FreeRTOS loopTask
  DRAM_STARVATION,    // Profile 3: Memory leak dropping DRAM < 25.6KB
  SCHEDULER_PEG,      // Profile 4: Blocking loop delay > 250ms
  WIFI_BLACKOUT,      // Profile 5: Suppress Wi-Fi to test 5-min ceiling
  SAFE_RECOVERY_LOOP  // Profile 6: Crash 3 times after commit
};

#if defined(OPENHVAC_FAULT_INJECTION)

class FaultInjector {
 public:
  static void init();
  static void on_setup_stage();
  static void on_loop_tick(uint32_t now_ms, bool is_safe_recovery = false);
  static bool is_wifi_blackout_active();

 private:
  static FaultType active_fault_;
  static uint32_t trigger_delay_ms_;
  static uint32_t setup_time_ms_;
  static bool triggered_;
};

#else

// Zero production overhead / completely compiled away in release builds
class FaultInjector {
 public:
  static void init() {}
  static void on_setup_stage() {}
  static void on_loop_tick(uint32_t, bool = false) {}
  static bool is_wifi_blackout_active() { return false; }
};

#endif

}  // namespace openhvac_core
}  // namespace esphome
