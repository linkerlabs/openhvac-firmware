#include "fault_injector.h"
#include <cstdio>
#include <cstdlib>

#if defined(OPENHVAC_FAULT_INJECTION)

#ifdef USE_ESP32
#include <esp_system.h>
#include <esp_heap_caps.h>
#include "esphome/core/hal.h"
#endif

namespace esphome {
namespace openhvac_core {

FaultType FaultInjector::active_fault_ = FaultType::NONE;
uint32_t FaultInjector::trigger_delay_ms_ = 0;
uint32_t FaultInjector::setup_time_ms_ = 0;
bool FaultInjector::triggered_ = false;

void FaultInjector::init() {
#if defined(OPENHVAC_FAULT_BOOT_PANIC)
  active_fault_ = FaultType::BOOT_PANIC;
  trigger_delay_ms_ = 0;
#elif defined(OPENHVAC_FAULT_TWDT_FREEZE)
  active_fault_ = FaultType::TWDT_FREEZE;
  trigger_delay_ms_ = 10000;
#elif defined(OPENHVAC_FAULT_DRAM_STARVATION)
  active_fault_ = FaultType::DRAM_STARVATION;
  trigger_delay_ms_ = 2000;
#elif defined(OPENHVAC_FAULT_SCHEDULER_PEG)
  active_fault_ = FaultType::SCHEDULER_PEG;
  trigger_delay_ms_ = 2000;
#elif defined(OPENHVAC_FAULT_WIFI_BLACKOUT)
  active_fault_ = FaultType::WIFI_BLACKOUT;
  trigger_delay_ms_ = 0;
#elif defined(OPENHVAC_FAULT_SAFE_RECOVERY_LOOP)
  active_fault_ = FaultType::SAFE_RECOVERY_LOOP;
  trigger_delay_ms_ = 32000;
#else
  active_fault_ = FaultType::NONE;
  trigger_delay_ms_ = 0;
#endif
  triggered_ = false;
  setup_time_ms_ = 0;
}

bool FaultInjector::is_wifi_blackout_active() {
  return active_fault_ == FaultType::WIFI_BLACKOUT;
}

void FaultInjector::on_setup_stage() {
  if (active_fault_ == FaultType::BOOT_PANIC) {
    fputs("\n[FAULT INJECTION] Executing Profile 1: BOOT_PANIC (Instant abort())\n", stdout);
    fflush(stdout);
#ifdef USE_ESP32
    volatile int *bad_ptr = nullptr;
    *bad_ptr = 0xDEADBEEF;
#endif
    abort();
  }
}

void FaultInjector::on_loop_tick(uint32_t now_ms, bool is_safe_recovery) {
  if (active_fault_ == FaultType::NONE) return;

  // Option 2 Rescue Mode Guard: If device is in Safe Recovery Mode,
  // NEVER inject faults. Safe Recovery is the dedicated lifeboat for OTA rescue!
  if (is_safe_recovery) {
    if (!triggered_) {
      fputs("\n[FAULT INJECTION] Safe Recovery Mode active: fault injection disarmed for rescue OTA.\n", stdout);
      fflush(stdout);
      triggered_ = true;
    }
    return;
  }

  if (setup_time_ms_ == 0) {
    setup_time_ms_ = now_ms;
  }
  if (now_ms - setup_time_ms_ < trigger_delay_ms_) return;

  switch (active_fault_) {
    case FaultType::TWDT_FREEZE:
      if (!triggered_) {
        triggered_ = true;
        fputs("\n[FAULT INJECTION] Executing Profile 2: TWDT_FREEZE (Infinite loop)\n", stdout);
        fflush(stdout);
        while (true) {
          // Spin without yielding to FreeRTOS loopTask; hardware TWDT will fire in ~15s
        }
      }
      break;

    case FaultType::DRAM_STARVATION:
#ifdef USE_ESP32
      if (!triggered_) {
        fputs("\n[FAULT INJECTION] Executing Profile 3: DRAM_STARVATION (Leaking Heap < 24KB)\n", stdout);
        fflush(stdout);
        // Leak DRAM down to ~22KB (below 25.6KB MIN_FREE_DRAM threshold, but leaving lwIP breathing room)
        while (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > 22528) {
          volatile void *p = malloc(1024);
          if (!p) break;
          (void)p;
        }
        triggered_ = true;
      }
#endif
      break;

    case FaultType::SCHEDULER_PEG:
      fputs("\n[FAULT INJECTION] Executing Profile 4: SCHEDULER_PEG (Blocking 350ms)\n", stdout);
      fflush(stdout);
#ifdef USE_ESP32
      delay(350);
#endif
      break;

    case FaultType::WIFI_BLACKOUT:
      // Controlled via is_wifi_blackout_active() -> blocks proof of life in boot_qualifier
      break;

    case FaultType::SAFE_RECOVERY_LOOP:
      if (!triggered_) {
        triggered_ = true;
        fputs("\n[FAULT INJECTION] Executing Profile 6: SAFE_RECOVERY_LOOP (Post-commit panic)\n", stdout);
        fflush(stdout);
        abort();
      }
      break;

    default:
      break;
  }
}

}  // namespace openhvac_core
}  // namespace esphome

#endif  // OPENHVAC_FAULT_INJECTION
