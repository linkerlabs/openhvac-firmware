#pragma once

#include <string>

namespace esphome {

// Host stub: fixed MAC so banner tests are deterministic.
inline std::string get_mac_address_pretty() { return "AA:BB:CC:DD:EE:FF"; }

}  // namespace esphome
