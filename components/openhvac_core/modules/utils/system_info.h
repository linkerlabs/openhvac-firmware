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

// The image build SHA as 16 lowercase hex chars (first 8 bytes of esp_app_desc_t::app_elf_sha256); needs out_len >= 17.
// On failure `out_buf` is an empty string and false is returned. Host builds report all zeros.
bool get_build_sha(char *out_buf, size_t out_len);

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
// Unix seconds of the build, from the compiler's __DATE__ / __TIME__. The one build-time source for telemetry,
// the firmware history record and the boot banner.
uint32_t get_build_epoch();
const char *get_brand();
const char *get_git_commit();
const char *get_git_branch();
const char *get_hvac_integration();
const char *get_hvac_lib_version();

}  // namespace system_info
}  // namespace openhvac_core
}  // namespace esphome
