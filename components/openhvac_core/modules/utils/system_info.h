#pragma once

#include <string>
#include <cstdint>

namespace esphome {
namespace openhvac_core {
namespace system_info {

// Minimal network status interface for Clean Architecture & Dual-Target SIL testing
struct NetworkStatus {
  std::string ip{"Offline / Connecting..."};
  std::string ssid{"Disconnected"};
  int8_t rssi{-127};
  bool connected{false};
};

class INetworkStatusProvider {
 public:
  virtual ~INetworkStatusProvider() = default;
  virtual NetworkStatus get_network_status() const = 0;
};

// Allows injecting a network status provider (for Host SIL unit tests)
void set_network_status_provider(INetworkStatusProvider *provider);

#ifndef USE_ESP32
// Host test hooks to simulate environment without physical hardware
void set_mock_internal_temp_c(float temp);
void set_mock_elf_sha256(const std::string &sha);
#endif

// Queries active IPv4 address (Station or Fallback AP)
std::string get_ip_address();

// Queries base MAC address formatted as hex string (e.g. "AA:BB:CC:DD:EE:FF")
std::string get_mac_address();

// Queries associated Wi-Fi SSID
std::string get_wifi_ssid();

// Queries current Wi-Fi RSSI in dBm (-127 if disconnected)
int8_t get_wifi_rssi();

// Reads 64-character SHA-256 hash of the compiled ELF binary
std::string get_elf_sha256();

// Returns first 8 characters of the ELF SHA-256 hash (heap-allocated std::string)
std::string get_short_sha();

// Zero-allocation short SHA copy into caller-provided stack buffer (minimum 9 bytes)
bool get_short_sha(char *out_buf, size_t out_len);

// Formats compiled Git branch, commit, and date/time summary
std::string get_build_summary();

// Formats compiled HVAC integration and library version summary
std::string get_hvac_lib_summary();

// Formats uptime seconds into a human-readable, nicely packed string.
// Adaptive formats:
//   >= 1 day:   "1d 04h 12m 30s"
//   >= 1 hour:  "4h 12m 30s"
//   >= 1 min:   "17m 56s"
//   < 1 min:    "45s"
size_t format_uptime(uint32_t uptime_sec, char *buf, size_t buf_len);
std::string format_uptime(uint32_t uptime_sec);

// Queries on-chip SoC internal die temperature in Celsius (returns NAN if unavailable)
float get_internal_temp_c();

// Compiled metadata accessors
const char *get_firmware_version();
const char *get_brand();
const char *get_git_commit();
const char *get_git_branch();
const char *get_hvac_integration();
const char *get_hvac_lib_version();

}  // namespace system_info
}  // namespace openhvac_core
}  // namespace esphome
