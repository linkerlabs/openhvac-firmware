#pragma once

// NVS usage of the default `nvs` partition (WP-SETUP-1, D9). Read on demand when the `system` telemetry slice is requested;
// never from loop(), never part of PlatformSnapshot (so device_boot does not pay for it). Entries are 32 bytes each.

#include <cstdint>

#ifdef USE_ESP32
#include <nvs.h>
#include <nvs_flash.h>
#endif

namespace esphome {
namespace openhvac_core {

struct NvsStats {
  bool valid{false};  // false: the read failed (or a host build); the telemetry keys are then omitted
  uint32_t used{0};
  uint32_t free{0};
  uint32_t total{0};
  uint32_t namespaces{0};
};

// One call of nvs_get_stats(nullptr, ...): a walk over the page headers of the 20 KB partition (a few hundred microseconds).
inline NvsStats read_nvs_stats() {
  NvsStats s;
#ifdef USE_ESP32
  nvs_stats_t st;
  if (nvs_get_stats(nullptr, &st) == ESP_OK) {
    s.valid = true;
    s.used = static_cast<uint32_t>(st.used_entries);
    s.free = static_cast<uint32_t>(st.free_entries);
    s.total = static_cast<uint32_t>(st.total_entries);
    s.namespaces = static_cast<uint32_t>(st.namespace_count);
  }
#endif
  return s;
}

}  // namespace openhvac_core
}  // namespace esphome
