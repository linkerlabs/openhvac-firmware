#include "framework/test_framework.h"
#include "../../components/captive_portal/portal_logic.h"
#include <cstring>
#include <string>

using namespace esphome::captive_portal;

TEST_CASE(test_portal_post_wifisave_is_the_only_post_route) {
  CHECK(decide_portal_route(PortalMethod::POST, "/wifisave", true) == PortalRoute::WIFISAVE);
  CHECK(decide_portal_route(PortalMethod::POST, "/", true) == PortalRoute::NONE);
  CHECK(decide_portal_route(PortalMethod::POST, "/config.json", true) == PortalRoute::NONE);
  CHECK(decide_portal_route(PortalMethod::POST, "/anything", true) == PortalRoute::NONE);
  CHECK(decide_portal_route(PortalMethod::POST, "/wifisave2", true) == PortalRoute::NONE);
}

TEST_CASE(test_portal_resetkey_is_post_only_and_needs_the_hotspot) {
  CHECK(decide_portal_route(PortalMethod::POST, "/resetkey", true) == PortalRoute::RESETKEY);
  CHECK(decide_portal_route(PortalMethod::GET, "/resetkey", true) == PortalRoute::PAGE);  // a probe or a link removes nothing
  CHECK(decide_portal_route(PortalMethod::POST, "/resetkey", false) == PortalRoute::NONE);
  CHECK(decide_portal_route(PortalMethod::POST, "/resetkey2", true) == PortalRoute::NONE);
}

TEST_CASE(test_portal_connection_must_come_through_the_hotspot) {
  CHECK(connection_is_from_hotspot("192.168.4.1", "192.168.4.2", "192.168.4.1"));
  CHECK_FALSE(connection_is_from_hotspot("192.168.3.175", "192.168.3.10", "192.168.4.1"));  // home network
  CHECK_FALSE(connection_is_from_hotspot("192.168.4.1", "192.168.3.10", "192.168.4.1"));    // hotspot address, home sender
  CHECK_FALSE(connection_is_from_hotspot("192.168.4.1", "192.168.40.2", "192.168.4.1"));
  CHECK_FALSE(connection_is_from_hotspot("0.0.0.0", "0.0.0.0", "0.0.0.0"));                  // no hotspot
  CHECK_FALSE(connection_is_from_hotspot(nullptr, "192.168.4.2", "192.168.4.1"));
}

TEST_CASE(test_portal_key_reset_decision) {
  CHECK(decide_key_reset(true, true, "RESET") == KeyResetDecision::ACCEPT);
  CHECK(decide_key_reset(false, true, "RESET") == KeyResetDecision::NOT_FROM_HOTSPOT);
  CHECK(decide_key_reset(true, true, "") == KeyResetDecision::NOT_CONFIRMED);
  CHECK(decide_key_reset(true, true, "reset") == KeyResetDecision::NOT_CONFIRMED);
  CHECK(decide_key_reset(true, false, "RESET") == KeyResetDecision::NO_KEY);
}

TEST_CASE(test_portal_get_wifisave_never_saves) {
  // AP mode: served as a plain portal page (captive-portal probe), never as the save handler
  CHECK(decide_portal_route(PortalMethod::GET, "/wifisave", true) == PortalRoute::PAGE);
  // Hotspot down: not ours
  CHECK(decide_portal_route(PortalMethod::GET, "/wifisave", false) == PortalRoute::NONE);
}

TEST_CASE(test_portal_other_methods_never_handled) {
  CHECK(decide_portal_route(PortalMethod::OTHER, "/wifisave", true) == PortalRoute::NONE);
  CHECK(decide_portal_route(PortalMethod::OTHER, "/", true) == PortalRoute::NONE);
  CHECK(decide_portal_route(PortalMethod::GET, nullptr, true) == PortalRoute::NONE);
}

TEST_CASE(test_portal_ap_mode_catches_all_get) {
  CHECK(decide_portal_route(PortalMethod::GET, "/", true) == PortalRoute::PAGE);
  CHECK(decide_portal_route(PortalMethod::GET, "/generate_204", true) == PortalRoute::PAGE);
  CHECK(decide_portal_route(PortalMethod::GET, "/hotspot-detect.html", true) == PortalRoute::PAGE);
  CHECK(decide_portal_route(PortalMethod::GET, "/config.json", true) == PortalRoute::CONFIG);
}

TEST_CASE(test_portal_serves_nothing_without_the_hotspot) {
  CHECK(decide_portal_route(PortalMethod::GET, "/", false) == PortalRoute::NONE);
  CHECK(decide_portal_route(PortalMethod::GET, "/index.html", false) == PortalRoute::NONE);
  CHECK(decide_portal_route(PortalMethod::GET, "/config.json", false) == PortalRoute::NONE);
  CHECK(decide_portal_route(PortalMethod::GET, "/update", false) == PortalRoute::NONE);
  CHECK(decide_portal_route(PortalMethod::POST, "/wifisave", false) == PortalRoute::NONE);
}

TEST_CASE(test_portal_credential_bounds) {
  CHECK(credentials_within_bounds("home", "secret"));
  CHECK(credentials_within_bounds("home", ""));                       // open network
  CHECK_FALSE(credentials_within_bounds("", "secret"));               // empty SSID
  CHECK(credentials_within_bounds(std::string(32, 'a'), std::string(64, 'b')));
  CHECK_FALSE(credentials_within_bounds(std::string(33, 'a'), "x"));  // SSID too long
  CHECK_FALSE(credentials_within_bounds("home", std::string(65, 'b')));  // PSK too long
}

TEST_CASE(test_portal_json_escape_quotes_and_backslash) {
  char out[64];
  json_escape_into(out, sizeof(out), "My \"Home\" \\ Net");
  CHECK_EQ(std::string(out), std::string("My \\\"Home\\\" \\\\ Net"));
}

TEST_CASE(test_portal_json_escape_control_chars) {
  char out[64];
  json_escape_into(out, sizeof(out), "a\nb\rc\td\be\ff");
  CHECK_EQ(std::string(out), std::string("a\\nb\\rc\\td\\be\\ff"));

  const char raw[] = {'x', 0x01, 'y', 0x1f, 'z', 0x7f, 0};
  json_escape_into(out, sizeof(out), raw);
  CHECK_EQ(std::string(out), std::string("x\\u0001y\\u001fz\\u007f"));
}

TEST_CASE(test_portal_json_escape_passes_utf8_and_plain) {
  char out[64];
  json_escape_into(out, sizeof(out), "caf\xC3\xA9 net-1");
  CHECK_EQ(std::string(out), std::string("caf\xC3\xA9 net-1"));
}

TEST_CASE(test_portal_json_escape_is_bounded_and_never_splits_sequences) {
  // 3-byte buffer holds 2 payload bytes. A 2-byte escape fits once, the next one must not be cut in half.
  char out[4];
  size_t n = json_escape_into(out, sizeof(out), "\"\"");
  CHECK_EQ(n, 2u);
  CHECK_EQ(std::string(out), std::string("\\\""));

  char tiny[1];
  CHECK_EQ(json_escape_into(tiny, sizeof(tiny), "abc"), 0u);
  CHECK_EQ(tiny[0], '\0');

  // A worst-case 32-byte SSID of control chars fits in the documented buffer size without loss
  char ssid[32 * PORTAL_JSON_MAX_EXPANSION + 1];
  std::string ctl(32, '\x01');
  CHECK_EQ(json_escape_into(ssid, sizeof(ssid), ctl.c_str()), 32u * 6u);

  CHECK_EQ(json_escape_into(nullptr, 4, "x"), 0u);
  char z[4];
  CHECK_EQ(json_escape_into(z, sizeof(z), nullptr), 0u);
}
