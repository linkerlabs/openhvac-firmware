#pragma once

// The setup hotspot (the access point a board without Wi-Fi credentials opens): its name and its password. The decisions are pure
// and host tested (setup_ap_name.h, parse_ap_password() in modules/hardware/factory_data.h); these calls reach into the Wi-Fi
// component. Both are called from OpenHVACCore::setup() before the Wi-Fi component is set up, because it may start the hotspot at once.

namespace esphome {
namespace openhvac_core {

// Puts the board's MAC suffix into the hotspot name: "OpenHVAC Setup" becomes "OpenHVAC 92C2D4 Setup".
void apply_setup_ap_name();

// Gives the hotspot the per-device WPA2 password of factory_data; without a valid block it stays open.
void apply_setup_ap_password();

}  // namespace openhvac_core
}  // namespace esphome
