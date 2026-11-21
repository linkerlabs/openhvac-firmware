#include "framework/test_framework.h"
#include "modules/events/event_dispatcher.h"
#include "modules/events/openhvac_events.h"
#include "modules/lifecycle/ota_slot_manager.h"
#include "modules/lifecycle/system_lifecycle.h"
#include "modules/telemetry/telemetry_dispatcher.h"
#include "modules/utils/bounded_json_writer.h"
#include "mock_json.h"
#include "esphome/core/hal.h"
#include <string>
#include <map>
#include <vector>

using namespace esphome::openhvac_core;

TEST_CASE(test_event_dispatcher_rollback_latching) {
  EventDispatcher dispatcher;

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured_events;
  dispatcher.set_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    captured_events.emplace_back(event, data);
  });

  // 1. Dispatch rollback while offline (e.g. boot time before Wi-Fi/API)
  OtaRollbackEvent rb{"ota_1", "1.0.1", "ota_0", "bootloop_detected", 1};
  dispatcher.dispatch_rollback(rb);

  CHECK(dispatcher.has_pending_rollback());
  CHECK_EQ(std::string(dispatcher.get_pending_rollback().failed_slot), "ota_1");
  CHECK_EQ(std::string(dispatcher.get_pending_rollback().failed_ver), "1.0.1");
  CHECK_EQ(dispatcher.get_pending_rollback().rollback_count, 1u);

  // Since mock API is offline, no events emitted directly yet
  CHECK_EQ(captured_events.size(), 0u);

  // 2. Client connects: handshake flushes pending rollback event
  dispatcher.on_client_connected();

  CHECK_FALSE(dispatcher.has_pending_rollback());
  CHECK_EQ(captured_events.size(), 1u);
  CHECK_EQ(captured_events[0].first, HA_OPENHVAC_EVENT_NAME);
  CHECK_EQ(captured_events[0].second.at("event"), "ota_rollback");
  CHECK_EQ(captured_events[0].second.at("failed_slot"), "ota_1");
  CHECK_EQ(captured_events[0].second.at("failed_ver"), "1.0.1");
  CHECK_EQ(captured_events[0].second.at("reverted_slot"), "ota_0");
  CHECK_EQ(captured_events[0].second.at("reason"), "bootloop_detected");
  CHECK_EQ(captured_events[0].second.at("rollback_count"), "1");
}

TEST_CASE(test_event_dispatcher_rollback_with_silicon_reason) {
  EventDispatcher dispatcher;

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured_events;
  dispatcher.set_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    captured_events.emplace_back(event, data);
  });

  OtaRollbackEvent rb{"ota_1", "1.0.1", "ota_0", "panic_crash", 2};
  dispatcher.dispatch_rollback(rb);
  dispatcher.on_client_connected();

  CHECK_EQ(captured_events.size(), 1u);
  CHECK_EQ(captured_events[0].second.at("reason"), "panic_crash");
  CHECK_EQ(captured_events[0].second.at("rollback_count"), "2");
}

TEST_CASE(test_event_dispatcher_stability_sealed) {
  EventDispatcher dispatcher;

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured_events;
  dispatcher.set_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    captured_events.emplace_back(event, data);
  });

  // 1. Dispatch while API client is not connected yet (latched)
  dispatcher.dispatch_stability_sealed("ota_0", 30);
  CHECK(dispatcher.has_pending_stability());
  CHECK_EQ(captured_events.size(), 0u);

  // 2. Client connects: flushes latched event
  dispatcher.on_client_connected();

  CHECK_FALSE(dispatcher.has_pending_stability());
  CHECK_EQ(captured_events.size(), 1u);
  CHECK_EQ(captured_events[0].first, HA_OPENHVAC_EVENT_NAME);
  CHECK_EQ(captured_events[0].second.at("event"), "flash_stability_sealed");
  CHECK_EQ(captured_events[0].second.at("slot"), "ota_0");
  CHECK_EQ(captured_events[0].second.at("uptime_s"), "30");
}

TEST_CASE(test_event_dispatcher_power_fault_edge_trigger) {
  openhvac_test::set_millis(1000);
  EventDispatcher dispatcher;

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured_events;
  dispatcher.set_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    captured_events.emplace_back(event, data);
  });

  // Initial dispatch at t=1000: in_fault = true
  dispatcher.dispatch_power_fault({true, -320, 2980}, 1000);
  CHECK_EQ(captured_events.size(), 1u);
  CHECK_EQ(captured_events[0].second.at("event"), "power_fault_triggered");
  CHECK_EQ(captured_events[0].second.at("dip_mv"), "-320");
  CHECK_EQ(captured_events[0].second.at("supply_mv"), "2980");

  // Duplicate in_fault = true must be suppressed by edge-trigger filter
  dispatcher.dispatch_power_fault({true, -310, 2990}, 1100);
  CHECK_EQ(captured_events.size(), 1u);

  // Advance time past 2.0s cooldown window
  openhvac_test::set_millis(1000 + 2005);

  // Recovery: in_fault = false must trigger power_fault_cleared
  dispatcher.dispatch_power_fault({false, -40, 3310}, 1000 + 2005);
  CHECK_EQ(captured_events.size(), 2u);
  CHECK_EQ(captured_events[1].second.at("event"), "power_fault_cleared");

  // Duplicate in_fault = false must be suppressed
  dispatcher.dispatch_power_fault({false, -30, 3315}, 1000 + 2100);
  CHECK_EQ(captured_events.size(), 2u);
}

TEST_CASE(test_event_dispatcher_power_fault_rate_limiter_and_trailing_settled_latch) {
  openhvac_test::set_millis(1000);
  EventDispatcher dispatcher;
  dispatcher.set_power_fault_cooldown(2000);

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured_events;
  dispatcher.set_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    captured_events.emplace_back(event, data);
  });

  // 1. Initial fault at t=1000: leading-edge fires immediately (0ms latency)
  dispatcher.dispatch_power_fault({true, -350, 2950}, 1000);
  CHECK_EQ(captured_events.size(), 1u);
  CHECK_EQ(captured_events[0].second.at("event"), "power_fault_triggered");
  CHECK_FALSE(dispatcher.has_pending_power_fault());

  // 2. Chatter within cooldown window: t=1200 power recovers -> latched, NOT fired immediately
  dispatcher.dispatch_power_fault({false, -20, 3310}, 1200);
  CHECK_EQ(captured_events.size(), 1u);  // Still only 1 event
  CHECK(dispatcher.has_pending_power_fault());

  // 3. Loop at t=1800 (cooldown not yet reached): trailing update remains latched
  dispatcher.loop(1800);
  CHECK_EQ(captured_events.size(), 1u);
  CHECK(dispatcher.has_pending_power_fault());

  // 4. Power dips again at t=1900 (bounces back to fault state):
  // Since candidate matches the already-emitted state (in_fault=true), pending latch is cancelled!
  dispatcher.dispatch_power_fault({true, -300, 2990}, 1900);
  CHECK_EQ(captured_events.size(), 1u);
  CHECK_FALSE(dispatcher.has_pending_power_fault());

  // 5. Power recovers at t=2100 (still within 2000ms from t=1000 emission):
  dispatcher.dispatch_power_fault({false, -10, 3320}, 2100);
  CHECK_EQ(captured_events.size(), 1u);
  CHECK(dispatcher.has_pending_power_fault());

  // 6. Cooldown window expires: loop at t=3005 flushes the settled trailing state
  dispatcher.loop(3005);
  CHECK_EQ(captured_events.size(), 2u);
  CHECK_EQ(captured_events[1].second.at("event"), "power_fault_cleared");
  CHECK_EQ(captured_events[1].second.at("supply_mv"), "3320");
  CHECK_FALSE(dispatcher.has_pending_power_fault());
}

TEST_CASE(test_event_dispatcher_bus_link_edge_trigger) {
  openhvac_test::set_millis(1000);
  EventDispatcher dispatcher;
  dispatcher.set_bus_link_cooldown(1000);

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured_events;
  dispatcher.set_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    captured_events.emplace_back(event, data);
  });

  // Cable disconnected at t=1000
  dispatcher.dispatch_bus_link({false, false, "bus_silent"}, 1000);
  CHECK_EQ(captured_events.size(), 1u);
  CHECK_EQ(captured_events[0].second.at("event"), "bus_disconnected");

  // Duplicate disconnected suppressed
  dispatcher.dispatch_bus_link({false, false, "bus_silent"}, 2050);
  CHECK_EQ(captured_events.size(), 1u);

  // Connected with polarity inverted at t=2100 (after 1000ms cooldown)
  dispatcher.dispatch_bus_link({true, true, "polarity_inverted", "polarity_inverted"}, 2100);
  CHECK_EQ(captured_events.size(), 2u);
  CHECK_EQ(captured_events[1].second.at("event"), "bus_connected");
  CHECK_EQ(captured_events[1].second.at("polarity_inverted"), "true");

  // Classified framing fault at t=3200
  dispatcher.dispatch_bus_link({false, false, "framing_fault", "noisy"}, 3200);
  CHECK_EQ(captured_events.size(), 3u);
  CHECK_EQ(captured_events[2].second.at("event"), "bus_disconnected");
  CHECK_EQ(captured_events[2].second.at("reason"), "framing_fault");
  CHECK_EQ(captured_events[2].second.at("bus_status"), "noisy");

  // Classified protocol mismatch at t=4300
  dispatcher.dispatch_bus_link({false, false, "protocol_mismatch", "protocol_mismatch"}, 4300);
  CHECK_EQ(captured_events.size(), 4u);
  CHECK_EQ(captured_events[3].second.at("event"), "bus_disconnected");
  CHECK_EQ(captured_events[3].second.at("reason"), "protocol_mismatch");
  CHECK_EQ(captured_events[3].second.at("bus_status"), "protocol_mismatch");
}

TEST_CASE(test_event_dispatcher_bus_link_rate_limiter_and_trailing_settled_latch) {
  openhvac_test::set_millis(1000);
  EventDispatcher dispatcher;
  dispatcher.set_bus_link_cooldown(1000);

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured_events;
  dispatcher.set_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    captured_events.emplace_back(event, data);
  });

  // 1. Initial link up at t=1000: leading-edge fires immediately (0ms latency)
  dispatcher.dispatch_bus_link({true, false, "active", "synced"}, 1000);
  CHECK_EQ(captured_events.size(), 1u);
  CHECK_EQ(captured_events[0].second.at("event"), "bus_connected");
  CHECK_FALSE(dispatcher.has_pending_bus_link());

  // 2. Loose cable chatter within 1000ms cooldown:
  // t=1200 disconnected -> latched, NOT fired immediately
  dispatcher.dispatch_bus_link({false, false, "bus_silent", "offline"}, 1200);
  CHECK_EQ(captured_events.size(), 1u);
  CHECK(dispatcher.has_pending_bus_link());

  // t=1400 connected again -> candidate matches emitted state -> cancelled!
  dispatcher.dispatch_bus_link({true, false, "active", "synced"}, 1400);
  CHECK_EQ(captured_events.size(), 1u);
  CHECK_FALSE(dispatcher.has_pending_bus_link());

  // t=1600 disconnected again -> latched
  dispatcher.dispatch_bus_link({false, false, "cable_disconnected", "offline"}, 1600);
  CHECK_EQ(captured_events.size(), 1u);
  CHECK(dispatcher.has_pending_bus_link());

  // 3. Loop at t=1800 (cooldown not expired): remains latched
  dispatcher.loop(1800);
  CHECK_EQ(captured_events.size(), 1u);
  CHECK(dispatcher.has_pending_bus_link());

  // 4. Cooldown window expires at t=2005 (1005ms after t=1000):
  dispatcher.loop(2005);
  CHECK_EQ(captured_events.size(), 2u);
  CHECK_EQ(captured_events[1].second.at("event"), "bus_disconnected");
  CHECK_EQ(captured_events[1].second.at("reason"), "cable_disconnected");
  CHECK_FALSE(dispatcher.has_pending_bus_link());
}

TEST_CASE(test_event_dispatcher_profile_mismatch_connection_latching) {
  EventDispatcher dispatcher;

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured_events;
  dispatcher.set_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    captured_events.emplace_back(event, data);
  });

  // 1. Dispatch profile mismatch during boot setup (while offline)
  dispatcher.dispatch_profile_mismatch("rev1_0", "rev2_0_future");
  CHECK(dispatcher.has_pending_profile_mismatch());
  CHECK_EQ(captured_events.size(), 0u);  // Not fired yet while offline

  // 2. Client connects: handshake flushes pending mismatch
  dispatcher.on_client_connected();
  CHECK_FALSE(dispatcher.has_pending_profile_mismatch());
  CHECK_EQ(captured_events.size(), 1u);
  CHECK_EQ(captured_events[0].first, HA_OPENHVAC_EVENT_NAME);
  CHECK_EQ(captured_events[0].second.at("event"), "profile_mismatch");
  CHECK_EQ(captured_events[0].second.at("expected"), "rev1_0");
  CHECK_EQ(captured_events[0].second.at("detected"), "rev2_0_future");
}

TEST_CASE(test_event_dispatcher_channel_isolation_zero_priority_inversion) {
  openhvac_test::set_millis(1000);
  EventDispatcher dispatcher;
  dispatcher.set_power_fault_cooldown(2000);
  dispatcher.set_bus_link_cooldown(1000);

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured_events;
  dispatcher.set_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    captured_events.emplace_back(event, data);
  });

  // 1. Bus link event fires at t=1000
  dispatcher.dispatch_bus_link({false, false, "cable_disconnected"}, 1000);
  CHECK_EQ(captured_events.size(), 1u);
  CHECK_EQ(captured_events[0].second.at("event"), "bus_disconnected");

  // 2. Critical power fault triggers at t=1005 (only 5ms later):
  // Must NOT be blocked or delayed by the recent bus link event!
  dispatcher.dispatch_power_fault({true, -400, 2900, "undervoltage"}, 1005);
  CHECK_EQ(captured_events.size(), 2u);
  CHECK_EQ(captured_events[1].second.at("event"), "power_fault_triggered");
  CHECK_EQ(captured_events[1].second.at("reason"), "undervoltage");
}

TEST_CASE(test_event_dispatcher_defensive_prefix_guard) {
  EventDispatcher dispatcher;

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured;
  dispatcher.set_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    captured.emplace_back(event, data);
  });

  // 1. Un-prefixed event name must be automatically prefixed with "esphome."
  dispatcher.emit_event("custom_alert", {{"status", "warning"}});
  CHECK_EQ(captured.size(), 1u);
  CHECK_EQ(captured[0].first, "esphome.custom_alert");
  CHECK_EQ(captured[0].second.at("status"), "warning");

  // 2. Already prefixed event must NOT be double-prefixed
  dispatcher.emit_event("esphome.another_event", {{"val", "123"}});
  CHECK_EQ(captured.size(), 2u);
  CHECK_EQ(captured[1].first, "esphome.another_event");

  // 3. Any third-party dotted domain must be preserved as-is
  dispatcher.emit_event("custom_domain.ping", {});
  CHECK_EQ(captured.size(), 3u);
  CHECK_EQ(captured[2].first, "custom_domain.ping");
}

TEST_CASE(test_event_dispatcher_lifecycle_reset) {
  EventDispatcher dispatcher;
  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured;
  dispatcher.set_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    captured.emplace_back(event, data);
  });

  // Latch several events while offline
  dispatcher.dispatch_rollback({"ota_1", "1.0.1", "ota_0", "bootloop", 1});
  dispatcher.dispatch_stability_sealed("ota_0", 30);
  dispatcher.dispatch_profile_mismatch("rev1_0", "rev2_0");

  CHECK(dispatcher.has_pending_rollback());
  CHECK(dispatcher.has_pending_stability());
  CHECK(dispatcher.has_pending_profile_mismatch());

  // Execute clean lifecycle reset
  dispatcher.reset();

  CHECK_FALSE(dispatcher.has_pending_rollback());
  CHECK_FALSE(dispatcher.has_pending_stability());
  CHECK_FALSE(dispatcher.has_pending_profile_mismatch());
  CHECK_FALSE(dispatcher.has_pending_power_fault());
  CHECK_FALSE(dispatcher.has_pending_bus_link());
}

TEST_CASE(test_event_dispatcher_dynamic_connection_predicate) {
  EventDispatcher dispatcher;
  bool is_connected = false;
  dispatcher.set_connection_predicate([&]() { return is_connected; });

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured;
  dispatcher.set_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    captured.emplace_back(event, data);
  });

  // 1. Dispatch while predicate returns false -> latched
  dispatcher.dispatch_profile_mismatch("rev1_0", "rev2_0_future");
  CHECK(dispatcher.has_pending_profile_mismatch());
  CHECK_EQ(captured.size(), 0u);

  // 2. Client connects: predicate returns true -> loop automatically flushes pending
  is_connected = true;
  dispatcher.loop(1000);

  CHECK_FALSE(dispatcher.has_pending_profile_mismatch());
  CHECK_EQ(captured.size(), 1u);
  CHECK_EQ(captured[0].second.at("event"), "profile_mismatch");
}

TEST_CASE(test_lifecycle_rollback_detection_and_telemetry_slice) {
  // 1. Reset RTC and set mock rollback condition from previous crash
  SystemLifecycle::reset_rtc_for_test();
  OtaSlotManager::reset_rtc_for_test();
  OtaSlotManager::set_mock_rollback_for_test(true, "ota_1", "1.0.1", 2);

  SystemLifecycle lifecycle;
  lifecycle.init();

  CHECK(lifecycle.is_ota_rolled_back());
  CHECK_EQ(std::string(lifecycle.get_state_name()), "Rollback Triggered");
  CHECK_EQ(lifecycle.get_failed_slot(), "ota_1");
  CHECK_EQ(lifecycle.get_failed_ver(), "1.0.1");
  CHECK_EQ(lifecycle.get_rollback_count(), 2u);
  CHECK(OtaSlotManager::is_rollback_pending());

  // 2. Build telemetry slice captures rollback information cleanly
  SystemVerdict v;
  v.flash_status = "rolled_back";
  v.fail_reason = "ota_rollback_triggered";
  v.app_version = "1.0.0";
  v.running_slot = "ota_0";
  snprintf(v.commit, sizeof(v.commit), "abcdef1");

  BuildTelemetrySlice slice;
  slice.flash_status = v.flash_status;
  slice.fail_reason = v.fail_reason;
  slice.firmware_version = v.app_version;
  slice.running_slot = v.running_slot;
  slice.uptime_s = 5;
  slice.failed_slot = lifecycle.get_failed_slot().c_str();
  slice.failed_ver = lifecycle.get_failed_ver().c_str();
  slice.rollback_count = OtaSlotManager::get_rollback_count();
  slice.rollback_pending = OtaSlotManager::is_rollback_pending();

  MockJsonObject root;
  auto writer = make_bounded_writer<256>(root, "flash");
  slice.serialize(writer);

  CHECK_EQ(root.get("flash_status"), "rolled_back");
  CHECK_EQ(root.get("fail_reason"), "ota_rollback_triggered");
  CHECK_EQ(root.get("running_slot"), "ota_0");
  CHECK_EQ(root.get("failed_slot"), "ota_1");
  CHECK_EQ(root.get("failed_ver"), "1.0.1");
  CHECK_EQ(root.get("rollback_cnt"), "2");

  // Clean up mock state
  OtaSlotManager::acknowledge_rollback_alert();
  CHECK_FALSE(OtaSlotManager::is_rollback_pending());
  OtaSlotManager::set_mock_rollback_for_test(false, "", "", 0);
  SystemLifecycle::reset_rtc_for_test();
  OtaSlotManager::reset_rtc_for_test();
}
