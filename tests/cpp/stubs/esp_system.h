#pragma once

#include <cstdint>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  ESP_RST_UNKNOWN = 0,    //!< Reset reason can not be determined
  ESP_RST_POWERON = 1,    //!< Reset due to power-on event
  ESP_RST_EXT = 2,        //!< Reset by external pin (not applicable for ESP32)
  ESP_RST_SW = 3,         //!< Software reset via esp_restart
  ESP_RST_PANIC = 4,      //!< Software reset due to exception/panic
  ESP_RST_INT_WDT = 5,    //!< Reset (software or hardware) due to interrupt watchdog
  ESP_RST_TASK_WDT = 6,   //!< Reset due to task watchdog
  ESP_RST_WDT = 7,        //!< Reset due to other watchdogs
  ESP_RST_DEEPSLEEP = 8,  //!< Reset after exiting deep sleep mode
  ESP_RST_BROWNOUT = 9,   //!< Brownout reset (software or hardware)
  ESP_RST_SDIO = 10,      //!< Reset over SDIO
} esp_reset_reason_t;

#ifdef __cplusplus
}
#endif

namespace openhvac_test {
inline esp_reset_reason_t g_mock_reset_reason = ESP_RST_POWERON;
inline void set_mock_reset_reason(esp_reset_reason_t reason) { g_mock_reset_reason = reason; }
inline void reset_mock_reset_reason() { g_mock_reset_reason = ESP_RST_POWERON; }
}  // namespace openhvac_test

inline esp_reset_reason_t esp_reset_reason(void) {
  return ::openhvac_test::g_mock_reset_reason;
}
