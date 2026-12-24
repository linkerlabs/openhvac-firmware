#include "framework/test_framework.h"
#include "test_board_helpers.h"
#include "../../components/openhvac_core/modules/utils/setup_ap_name.h"
#include <cstring>

using namespace esphome::openhvac_core;

static std::string ssid(const char *base, const char *host) {
  char out[SETUP_AP_SSID_MAX + 1];
  compose_setup_ap_ssid(base, host, out, sizeof(out));
  return std::string(out);
}

TEST_CASE(setup_ap_name_inserts_the_mac_suffix_before_setup) {
  CHECK(ssid("OpenHVAC Setup", "openhvac-92c2d4") == "OpenHVAC 92C2D4 Setup");
}

// The jig prints this name on the label and tests against the same examples.
TEST_CASE(setup_ap_name_is_the_contract_example) {
  const std::string contract = test_read_factory_contract();
  CHECK(contract.find("\"ssid_base\": \"OpenHVAC Setup\"") != std::string::npos);
  for (const char *host : {"openhvac-ddeeff", "openhvac-92c2d4"}) {
    CHECK(contract.find("\"ssid\": \"" + ssid("OpenHVAC Setup", host) + "\"") != std::string::npos);
  }
}

TEST_CASE(setup_ap_name_differs_per_board) {
  CHECK(ssid("OpenHVAC Setup", "openhvac-92c2d4") != ssid("OpenHVAC Setup", "openhvac-9363a8"));
}

TEST_CASE(setup_ap_name_without_setup_word_appends_the_suffix) {
  CHECK(ssid("OpenHVAC", "openhvac-92c2d4") == "OpenHVAC 92C2D4");
}

TEST_CASE(setup_ap_name_never_exceeds_32_bytes_and_keeps_the_suffix) {
  const std::string s = ssid("A Very Long Brand And Product Name Setup", "openhvac-92c2d4");
  CHECK(s.size() <= 32);
  CHECK(s.size() == 32);
  CHECK(s.substr(s.size() - 13) == " 92C2D4 Setup");
}

TEST_CASE(setup_ap_name_without_a_hostname_keeps_the_base) {
  CHECK(ssid("OpenHVAC Setup", "") == "OpenHVAC Setup");
  CHECK(ssid("OpenHVAC Setup", nullptr) == "OpenHVAC Setup");
  CHECK(ssid("OpenHVAC Setup", "abc") == "OpenHVAC Setup");
}
