#include "framework/test_framework.h"
#include "modules/event_dispatcher.h"
#include "modules/openhvac_events.h"
#include "modules/ota_slot_manager.h"
#include "modules/system_lifecycle.h"
#include "modules/telemetry_dispatcher.h"
#include "modules/bounded_json_writer.h"
#include "mock_json.h"
#include <string>
#include <map>
#include <vector>

using namespace esphome::openhvac_core;

TEST_CASE(test_event_dispatcher_rollback_latching) {
  EventDispatcher dispatcher;
  dispatcher.reset_state_for_test();

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured_events;
  dispatcher.set_mock_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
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
  CHECK_EQ(captured_events[0].first, "openhvac_event");
  CHECK_EQ(captured_events[0].second.at("event"), "ota_rollback");
  CHECK_EQ(captured_events[0].second.at("failed_slot"), "ota_1");
  CHECK_EQ(captured_events[0].second.at("failed_ver"), "1.0.1");
  CHECK_EQ(captured_events[0].second.at("reverted_slot"), "ota_0");
  CHECK_EQ(captured_events[0].second.at("reason"), "bootloop_detected");
  CHECK_EQ(captured_events[0].second.at("rollback_count"), "1");
}

TEST_CASE(test_event_dispatcher_rollback_with_silicon_reason) {
  EventDispatcher dispatcher;
  dispatcher.reset_state_for_test();

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured_events;
  dispatcher.set_mock_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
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
  dispatcher.reset_state_for_test();

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured_events;
  dispatcher.set_mock_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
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
  CHECK_EQ(captured_events[0].first, "openhvac_event");
  CHECK_EQ(captured_events[0].second.at("event"), "flash_stability_sealed");
  CHECK_EQ(captured_events[0].second.at("slot"), "ota_0");
  CHECK_EQ(captured_events[0].second.at("uptime_s"), "30");
}

TEST_CASE(test_event_dispatcher_power_fault_edge_trigger) {
  EventDispatcher dispatcher;
  dispatcher.reset_state_for_test();

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured_events;
  dispatcher.set_mock_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    captured_events.emplace_back(event, data);
  });

  // Initial dispatch: in_fault = true
  dispatcher.dispatch_power_fault({true, -320, 2980});
  CHECK_EQ(captured_events.size(), 1u);
  CHECK_EQ(captured_events[0].second.at("event"), "power_fault_triggered");
  CHECK_EQ(captured_events[0].second.at("dip_mv"), "-320");
  CHECK_EQ(captured_events[0].second.at("supply_mv"), "2980");

  // Duplicate in_fault = true must be suppressed by edge-trigger filter
  dispatcher.dispatch_power_fault({true, -310, 2990});
  CHECK_EQ(captured_events.size(), 1u);

  // Recovery: in_fault = false must trigger power_fault_cleared
  dispatcher.dispatch_power_fault({false, -40, 3310});
  CHECK_EQ(captured_events.size(), 2u);
  CHECK_EQ(captured_events[1].second.at("event"), "power_fault_cleared");

  // Duplicate in_fault = false must be suppressed
  dispatcher.dispatch_power_fault({false, -30, 3315});
  CHECK_EQ(captured_events.size(), 2u);
}

TEST_CASE(test_event_dispatcher_bus_link_edge_trigger) {
  EventDispatcher dispatcher;
  dispatcher.reset_state_for_test();

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured_events;
  dispatcher.set_mock_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    captured_events.emplace_back(event, data);
  });

  // Cable disconnected
  dispatcher.dispatch_bus_link({false, false, "bus_silent"});
  CHECK_EQ(captured_events.size(), 1u);
  CHECK_EQ(captured_events[0].second.at("event"), "bus_disconnected");

  // Duplicate disconnected suppressed
  dispatcher.dispatch_bus_link({false, false, "bus_silent"});
  CHECK_EQ(captured_events.size(), 1u);

  // Connected with polarity inverted
  dispatcher.dispatch_bus_link({true, true, "polarity_inverted", "polarity_inverted"});
  CHECK_EQ(captured_events.size(), 2u);
  CHECK_EQ(captured_events[1].second.at("event"), "bus_connected");
  CHECK_EQ(captured_events[1].second.at("polarity_inverted"), "true");

  // Classified framing fault
  dispatcher.dispatch_bus_link({false, false, "framing_fault", "noisy"});
  CHECK_EQ(captured_events.size(), 3u);
  CHECK_EQ(captured_events[2].second.at("event"), "bus_disconnected");
  CHECK_EQ(captured_events[2].second.at("reason"), "framing_fault");
  CHECK_EQ(captured_events[2].second.at("bus_status"), "noisy");

  // Classified protocol mismatch
  dispatcher.dispatch_bus_link({false, false, "protocol_mismatch", "protocol_mismatch"});
  CHECK_EQ(captured_events.size(), 4u);
  CHECK_EQ(captured_events[3].second.at("event"), "bus_disconnected");
  CHECK_EQ(captured_events[3].second.at("reason"), "protocol_mismatch");
  CHECK_EQ(captured_events[3].second.at("bus_status"), "protocol_mismatch");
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
