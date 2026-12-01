#pragma once

#include <esp_system.h>
#include "modules/lifecycle/system_rtc_store.h"
#include <string>

namespace esphome {
namespace openhvac_core {
namespace test {

/**
 * @brief Resets the simulated Silicon RTC Fast RAM store to clean cold-boot state.
 */
inline void reset_test_rtc() {
  reset_system_rtc();
}

/**
 * @brief Simulates a post-crash infant rollback condition by directly configuring
 * the Silicon RTC Fast RAM store latches, without contaminating production code.
 *
 * @param failed_slot Name of the failed partition ("ota_0" or "ota_1")
 * @param failed_version Version string of the condemned image
 * @param rollback_count Cumulative lifetime rollback counter
 * @param fail_reset_code Silicon reset reason code (e.g., 4 for panic/crash)
 */
inline void simulate_rollback_incident(
    const std::string &failed_slot = "ota_1",
    const std::string &failed_version = "v0.2.0",
    uint32_t rollback_count = 1,
    uint32_t fail_reset_code = 4) {
  // The trial image condemned itself (alert + fail code) and was still on probation (trial_seen); the boot of the old
  // image counts the rollback (WP-ID-1b), so the stored count is the one BEFORE this rollback.
  RtcStateStore::testing_raw().magic = OPENHVAC_RTC_MAGIC;
  RtcStateStore::testing_raw().pending_alert = 1;
  RtcStateStore::testing_raw().trial_seen = 1;
  RtcStateStore::testing_raw().rollback_count = rollback_count > 0 ? rollback_count - 1 : 0;
  RtcStateStore::testing_raw().last_fail_reset_code = fail_reset_code;
  RtcStateStore::testing_raw().fallback_address = (failed_slot == "ota_1") ? 0x00010000u : 0x00200000u;
}

inline void set_simulated_reset_reason(esp_reset_reason_t reason) {
  openhvac_test::set_mock_reset_reason(reason);
}

inline void reset_simulated_reset_reason() {
  openhvac_test::reset_mock_reset_reason();
}

}  // namespace test
}  // namespace openhvac_core
}  // namespace esphome
