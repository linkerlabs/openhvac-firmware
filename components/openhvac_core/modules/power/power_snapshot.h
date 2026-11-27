#pragma once

#include <cstdint>

namespace esphome {
namespace openhvac_core {

/// Plain value copy of the power rail state. Built by PowerMonitor::snapshot(); safe to construct in host tests.
struct PowerSnapshot {
  float voltage_v{0.0f};   // Filtered rail voltage
  float divider{2.0f};     // ADC divider ratio of the active board profile
  uint16_t cold_mv{0};     // Cold-boot baseline
  uint16_t post_rf_mv{0};  // Rail after the Wi-Fi radio came up (0 until sampled)
  int16_t max_dip_mv{0};   // Deepest sag since boot
  uint16_t noise_mv{0};    // Peak-to-peak noise spread
  bool fault{false};       // Rail is out of its nominal window
};

}  // namespace openhvac_core
}  // namespace esphome
