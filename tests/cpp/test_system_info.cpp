#include "framework/test_framework.h"
#include "modules/utils/system_info.h"
#include <cmath>
#include <string>

using namespace esphome::openhvac_core;

namespace {

class MockNetworkProvider : public system_info::INetworkStatusProvider {
 public:
  system_info::NetworkStatus status;

  system_info::NetworkStatus get_network_status() const override {
    return this->status;
  }
};

}  // namespace

TEST_CASE(system_info_default_disconnected_state) {
  // Ensure provider is cleared
  system_info::set_network_status_provider(nullptr);

  CHECK_EQ(system_info::get_ip_address(), "Offline / Connecting...");
  CHECK_EQ(system_info::get_wifi_ssid(), "Disconnected");
  CHECK_EQ(system_info::get_wifi_rssi(), -127);
}

TEST_CASE(system_info_network_provider_injection) {
  MockNetworkProvider mock;
  mock.status.connected = true;
  mock.status.ip = "192.168.4.100";
  mock.status.ssid = "LinkerLabs-Secure";
  mock.status.rssi = -62;

  system_info::set_network_status_provider(&mock);

  CHECK_EQ(system_info::get_ip_address(), "192.168.4.100");
  CHECK_EQ(system_info::get_wifi_ssid(), "LinkerLabs-Secure");
  CHECK_EQ(system_info::get_wifi_rssi(), -62);

  // Reverting to nullptr restores standard default behavior
  system_info::set_network_status_provider(nullptr);
  CHECK_EQ(system_info::get_ip_address(), "Offline / Connecting...");
  CHECK_EQ(system_info::get_wifi_ssid(), "Disconnected");
}

TEST_CASE(system_info_compiled_metadata_and_summaries) {
  const char *ver = system_info::get_firmware_version();
  CHECK(ver != nullptr);
  CHECK(std::string(ver).length() > 0);

  const char *brand = system_info::get_brand();
  CHECK(brand != nullptr);
  CHECK(std::string(brand).length() > 0);

  std::string build = system_info::get_build_summary();
  CHECK(build.find("@") != std::string::npos);
  CHECK(build.find("(") != std::string::npos);

  std::string hvac_lib = system_info::get_hvac_lib_summary();
  CHECK_FALSE(hvac_lib.empty());
}

TEST_CASE(system_info_mock_hardware_hooks) {
  // Mock internal temperature
  system_info::set_mock_internal_temp_c(38.2f);
  float temp = system_info::get_internal_temp_c();
  CHECK(std::isfinite(temp));
  CHECK_EQ(temp, 38.2f);

  // Clear mock temperature
  system_info::set_mock_internal_temp_c(NAN);
  CHECK_FALSE(std::isfinite(system_info::get_internal_temp_c()));

  // Mock ELF SHA256 and short SHA
  system_info::set_mock_elf_sha256("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
  CHECK_EQ(system_info::get_short_sha(), "01234567");
  CHECK_EQ(system_info::get_elf_sha256().length(), 64u);

  // Clear mock SHA
  system_info::set_mock_elf_sha256("");
  CHECK_EQ(system_info::get_short_sha(), "unknown");
}
