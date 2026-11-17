#pragma once

#include <string>
#include <cstdint>

namespace esphome {
namespace openhvac_core {
namespace system_info {

// Queries active IPv4 address (Station or Fallback AP)
std::string get_ip_address();

// Queries associated Wi-Fi SSID
std::string get_wifi_ssid();

// Queries current Wi-Fi RSSI in dBm (-127 if disconnected)
int8_t get_wifi_rssi();

// Reads 64-character SHA-256 hash of the compiled ELF binary
std::string get_elf_sha256();

// Returns first 8 characters of the ELF SHA-256 hash
std::string get_short_sha();

// Formats compiled Git branch, commit, and date/time summary
std::string get_build_summary();

// Formats compiled HVAC integration and library version summary
std::string get_hvac_lib_summary();

// Queries on-chip SoC internal die temperature in Celsius (returns NAN if unavailable)
float get_internal_temp_c();

// Compiled metadata accessors
const char *get_firmware_version();
const char *get_brand();

}  // namespace system_info
}  // namespace openhvac_core
}  // namespace esphome
