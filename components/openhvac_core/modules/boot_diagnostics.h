#pragma once

#include <cstdint>
#include <cstddef>

#ifdef USE_ESP32
#include <esp_system.h>
#endif

namespace esphome {
namespace openhvac_core {

enum class HalSyncState : uint8_t {
  SYNCED_EFUSE_AND_NVS  = 0,
  HEALED_NVS_FROM_EFUSE = 1,
  FALLBACK_NVS_ONLY     = 2,
  UNPROVISIONED_ERROR   = 3
};

#pragma pack(push, 1)
struct BootDiagnostics {
  // Lifecycle & Reset
  uint8_t            reset_reason_code{0};
  uint32_t           boot_count{0};
  uint32_t           prev_uptime_sec{0};

  // Silicon & HAL Identity
  uint8_t            pcb_major{1};
  uint8_t            pcb_minor{0};
  uint8_t            hw_variant{0};
  HalSyncState       hal_state{HalSyncState::FALLBACK_NVS_ONLY};
  uint16_t           identity_crc{0};

  // Rail Health (mV)
  uint16_t           v_cold_mv{0};
  uint16_t           v_post_rf_mv{0};
  int16_t            v_max_dip_mv{0};

  // HVAC Bus
  bool               ac_bus_detected{false};
  uint8_t            ac_sync_byte{0};
  uint16_t           ac_response_ms{0};

  // Network
  uint16_t           wifi_assoc_ms{0};
  int8_t             initial_rssi{0};
};
#pragma pack(pop)

extern BootDiagnostics g_boot_diag;

void init_boot_diagnostics_early();
void finalize_boot_diagnostics();
bool record_ac_bus_detected(uint32_t boot_time_ms);
const char *reset_reason_str(uint8_t reason_code);
const char *hal_state_str(HalSyncState state);

}  // namespace openhvac_core
}  // namespace esphome
