#include "framework/test_framework.h"
#include "modules/telemetry/diagnostic_tag_filter.h"
#include <string>

using namespace esphome::openhvac_core;

TEST_CASE(diagnostic_tag_filter_initial_state) {
  DiagnosticTagFilter filter;
  CHECK_EQ(filter.size(), 0u);
  CHECK_FALSE(filter.is_wildcard());
  CHECK_FALSE(filter.matches("anything"));
}

TEST_CASE(diagnostic_tag_filter_sanitization_and_deduplication) {
  DiagnosticTagFilter filter;

  // Add tags with quotes, whitespace, and case variants
  filter.add_tag("  \"hvac\"  ");
  filter.add_tag("'CN105'");
  filter.add_tag("[climate]");
  filter.add_tag("HVAC");  // Duplicate of "hvac" (case-insensitive)

  CHECK_EQ(filter.size(), 3u);
  CHECK_FALSE(filter.is_wildcard());

  const auto &tags = filter.get_tags();
  CHECK_EQ(tags[0], "hvac");
  CHECK_EQ(tags[1], "CN105");
  CHECK_EQ(tags[2], "climate");
}

TEST_CASE(diagnostic_tag_filter_csv_parsing) {
  DiagnosticTagFilter filter;
  filter.set_tags("uart,  \"cn105\",   'power_rail',  [wifi_status]  ");

  CHECK_EQ(filter.size(), 4u);
  CHECK_FALSE(filter.is_wildcard());

  CHECK(filter.matches("uart"));
  CHECK(filter.matches("UART"));  // Case insensitive
  CHECK(filter.matches("cn105"));
  CHECK(filter.matches("CN105"));
  CHECK(filter.matches("power_rail"));
  CHECK(filter.matches("wifi_status"));
  CHECK_FALSE(filter.matches("ble"));
}

TEST_CASE(diagnostic_tag_filter_wildcard_mode) {
  DiagnosticTagFilter filter;
  filter.set_tags("*");

  CHECK(filter.is_wildcard());

  // In wildcard mode, domain HVAC tags should match
  CHECK(filter.matches("mitsubishi"));
  CHECK(filter.matches("uart"));
  CHECK(filter.matches("climate"));
  CHECK(filter.matches("custom_sensor"));

  // Noisy ESPHome background infrastructure tags should be suppressed
  CHECK_FALSE(filter.matches("wifi"));
  CHECK_FALSE(filter.matches("api"));
  CHECK_FALSE(filter.matches("mdns"));
  CHECK_FALSE(filter.matches("ota"));
  CHECK_FALSE(filter.matches("esp-idf"));
  CHECK_FALSE(filter.matches("preferences"));
  CHECK_FALSE(filter.matches("scheduler"));
}

TEST_CASE(diagnostic_tag_filter_prefix_wildcard_matching) {
  DiagnosticTagFilter filter;
  filter.set_tags("CN105*, MITSUBISHI*");

  CHECK_FALSE(filter.is_wildcard());
  CHECK_EQ(filter.size(), 2u);

  // Exact or prefix match
  CHECK(filter.matches("CN105"));
  CHECK(filter.matches("CN105_PACKET"));
  CHECK(filter.matches("CN105:FRAME"));
  CHECK(filter.matches("cn105_rx"));  // Case insensitive
  CHECK(filter.matches("MITSUBISHI_HEAT"));
  CHECK(filter.matches("mitsubishi.core"));

  // Non-matching
  CHECK_FALSE(filter.matches("DAIKIN_PACKET"));
  CHECK_FALSE(filter.matches("UART"));
}

TEST_CASE(diagnostic_tag_filter_subsystem_delimiter_matching) {
  DiagnosticTagFilter filter;
  filter.set_tags("CN105");

  // Delimiters '.', '_', ':', '/' allow sub-tag matching
  CHECK(filter.matches("CN105"));
  CHECK(filter.matches("cn105"));
  CHECK(filter.matches("CN105_RX"));
  CHECK(filter.matches("CN105:DEBUG"));
  CHECK(filter.matches("CN105.PACKET"));
  CHECK(filter.matches("CN105/UART"));

  // Should NOT match unrelated tags that merely contain the substring without delimiter
  CHECK_FALSE(filter.matches("CN1050"));
  CHECK_FALSE(filter.matches("MY_CN105"));
}

TEST_CASE(diagnostic_tag_filter_null_and_empty_edge_cases) {
  DiagnosticTagFilter filter;
  filter.set_tags("uart");

  CHECK_FALSE(filter.matches(nullptr));
  CHECK_FALSE(filter.matches(""));

  filter.clear();
  CHECK_EQ(filter.size(), 0u);
  CHECK_FALSE(filter.matches("uart"));
}

TEST_CASE(diagnostic_tag_filter_openhvac_platform_tags_permitted) {
  DiagnosticTagFilter filter;
  filter.set_tags("CN105");

  // Authorized platform telemetry tags match even if not explicitly in brand CSV
  CHECK(filter.matches("openhvac.health"));
  CHECK(filter.matches("openhvac.banner"));
  CHECK(filter.matches("openhvac.bus"));
  CHECK(filter.matches("openhvac.power"));
  CHECK(filter.matches("openhvac.events"));
  CHECK(filter.matches("openhvac.diag_server"));

  // Generic internal openhvac tags remain suppressed to prevent recursion
  CHECK_FALSE(filter.matches("openhvac.telemetry"));
  CHECK_FALSE(filter.matches("openhvac.internal"));
}

TEST_CASE(diagnostic_tag_filter_wildcard_never_forwards_the_wifi_log) {
  // ESPHome prints the setup hotspot password under the "wifi" tag
  DiagnosticTagFilter filter;
  filter.set_tags("*");
  CHECK_FALSE(filter.matches("wifi"));
  CHECK_FALSE(filter.matches("wifi_esp32"));
}
