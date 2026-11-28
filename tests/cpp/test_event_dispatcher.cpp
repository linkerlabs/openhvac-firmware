#include "framework/test_framework.h"
#include "test_helpers.h"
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
  dispatcher.dispatch_stability_sealed({30000, "ota_0"});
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

TEST_CASE(test_event_dispatcher_trial_started_latching) {
  EventDispatcher dispatcher;

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured_events;
  dispatcher.set_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    captured_events.emplace_back(event, data);
  });

  // 1. Dispatch while API is offline (boot time)
  OtaTrialStartedEvent trial{"ota_1", "v1.2.0", 30, 1};
  dispatcher.dispatch_trial_started(trial);

  CHECK(dispatcher.has_pending_trial_started());
  CHECK_EQ(std::string(dispatcher.get_pending_trial_started().slot), "ota_1");
  CHECK_EQ(std::string(dispatcher.get_pending_trial_started().version), "v1.2.0");
  CHECK_EQ(dispatcher.get_pending_trial_started().probation_s, 30u);
  CHECK_EQ(captured_events.size(), 0u);

  // 2. Client connects: flushes latched event
  dispatcher.on_client_connected();

  CHECK_FALSE(dispatcher.has_pending_trial_started());
  CHECK_EQ(captured_events.size(), 1u);
  CHECK_EQ(captured_events[0].first, HA_OPENHVAC_EVENT_NAME);
  CHECK_EQ(captured_events[0].second.at("event"), "ota_trial_started");
  CHECK_EQ(captured_events[0].second.at("slot"), "ota_1");
  CHECK_EQ(captured_events[0].second.at("version"), "v1.2.0");
  CHECK_EQ(captured_events[0].second.at("probation_s"), "30");
  CHECK_EQ(captured_events[0].second.at("boot_count"), "1");
}

TEST_CASE(test_event_dispatcher_safe_recovery_latching_and_cleared) {
  EventDispatcher dispatcher;

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured_events;
  dispatcher.set_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    captured_events.emplace_back(event, data);
  });

  // 1. Enter Safe Recovery at boot (offline)
  SafeRecoveryEnteredEvent rec{"ota_0", 3, "Software Crash (Panic)", true};
  dispatcher.dispatch_safe_recovery_entered(rec);

  CHECK(dispatcher.has_pending_safe_recovery());
  CHECK_EQ(std::string(dispatcher.get_pending_safe_recovery().slot), "ota_0");
  CHECK_EQ(dispatcher.get_pending_safe_recovery().unstable_boots, 3u);
  CHECK_EQ(captured_events.size(), 0u);

  // 2. Client connects: flushes safe recovery entered event
  dispatcher.on_client_connected();

  CHECK_FALSE(dispatcher.has_pending_safe_recovery());
  CHECK_EQ(captured_events.size(), 1u);
  CHECK_EQ(captured_events[0].second.at("event"), "safe_recovery_entered");
  CHECK_EQ(captured_events[0].second.at("slot"), "ota_0");
  CHECK_EQ(captured_events[0].second.at("unstable_boots"), "3");
  CHECK_EQ(captured_events[0].second.at("reset_reason"), "Software Crash (Panic)");
  CHECK_EQ(captured_events[0].second.at("bus_suppressed"), "true");

  // 3. Device survives 30s in Safe Recovery: dispatches safe_recovery_cleared
  dispatcher.dispatch_safe_recovery_cleared({"ota_0", 30});
  CHECK_EQ(captured_events.size(), 2u);
  CHECK_EQ(captured_events[1].second.at("event"), "safe_recovery_cleared");
  CHECK_EQ(captured_events[1].second.at("slot"), "ota_0");
  CHECK_EQ(captured_events[1].second.at("uptime_s"), "30");
}

TEST_CASE(test_event_dispatcher_slot_swap_initiated) {
  EventDispatcher dispatcher;

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured_events;
  dispatcher.set_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    captured_events.emplace_back(event, data);
  });

  dispatcher.dispatch_slot_swap_initiated({"ota_0", "ota_1", "v1.1.0"});

  CHECK_EQ(captured_events.size(), 1u);
  CHECK_EQ(captured_events[0].second.at("event"), "ota_slot_swap_initiated");
  CHECK_EQ(captured_events[0].second.at("from_slot"), "ota_0");
  CHECK_EQ(captured_events[0].second.at("target_slot"), "ota_1");
  CHECK_EQ(captured_events[0].second.at("target_version"), "v1.1.0");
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
  dispatcher.dispatch_profile_mismatch({"rev1_0", "rev2_0_future"});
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
  dispatcher.dispatch_stability_sealed({30000, "ota_0"});
  dispatcher.dispatch_profile_mismatch({"rev1_0", "rev2_0"});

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
  dispatcher.dispatch_profile_mismatch({"rev1_0", "rev2_0_future"});
  CHECK(dispatcher.has_pending_profile_mismatch());
  CHECK(dispatcher.has_pending_boot_alerts());
  CHECK_EQ(captured.size(), 0u);

  // 2. Client connects: predicate returns true -> loop automatically flushes pending
  is_connected = true;
  dispatcher.loop(1000);

  CHECK_FALSE(dispatcher.has_pending_profile_mismatch());
  CHECK_FALSE(dispatcher.has_pending_boot_alerts());
  CHECK_EQ(captured.size(), 1u);
  CHECK_EQ(captured[0].second.at("event"), "profile_mismatch");
}

// Event-drop race: the API client connects before it subscribes to HA actions. A latched event must stay
// pending (and the rollback ack must NOT run) until the egress confirms delivery.
TEST_CASE(test_event_dispatcher_latched_event_survives_unsubscribed_client) {
  EventDispatcher dispatcher;
  bool connected = true;       // TCP/API client is up
  bool subscribed = false;     // but has not subscribed to HA actions yet
  int acks = 0;
  dispatcher.set_connection_predicate([&]() { return connected; });
  dispatcher.set_rollback_ack_callback([&]() { acks++; });

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured;
  dispatcher.set_checked_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    if (!subscribed) {
      return false;  // ESPHome: send_homeassistant_action() found no service_call_subscription
    }
    captured.emplace_back(event, data);
    return true;
  });

  // Dispatch with the client connected but unsubscribed: nothing delivered, nothing acked, still latched.
  dispatcher.dispatch_rollback({"ota_1", "1.0.1", "ota_0", "reset_during_trial", 1});
  dispatcher.dispatch_firmware_changed({});
  CHECK(dispatcher.has_pending_rollback());
  CHECK(dispatcher.has_pending_firmware_changed());
  CHECK_EQ(captured.size(), 0u);
  CHECK_EQ(acks, 0);

  // Still unsubscribed at the first retry tick: still pending, ack still not run.
  dispatcher.loop(1000);
  dispatcher.loop(1100);  // inside the 500 ms retry spacing: no new attempt
  CHECK(dispatcher.has_pending_rollback());
  CHECK_EQ(acks, 0);

  // Client subscribes: the next retry tick delivers everything and acks the rollback exactly once.
  subscribed = true;
  dispatcher.loop(1200);  // still inside the spacing since the 1000 attempt
  CHECK(dispatcher.has_pending_rollback());
  dispatcher.loop(1600);
  CHECK_FALSE(dispatcher.has_pending_rollback());
  CHECK_FALSE(dispatcher.has_pending_firmware_changed());
  CHECK_EQ(captured.size(), 2u);
  CHECK_EQ(acks, 1);

  // No duplicates afterwards.
  dispatcher.loop(5000);
  CHECK_EQ(captured.size(), 2u);
  CHECK_EQ(acks, 1);
}

TEST_CASE(test_connection_latch_keeps_event_when_emit_reports_failure) {
  ConnectionLatch<OtaRollbackEvent> latch;
  latch.set({"ota_1", "1.0.1", "ota_0", "x", 1});
  CHECK_FALSE(latch.flush([](const OtaRollbackEvent &) { return false; }));
  CHECK(latch.is_pending());
  CHECK(latch.flush([](const OtaRollbackEvent &) { return true; }));
  CHECK_FALSE(latch.is_pending());
  // void emit_fn keeps the old always-delivered behaviour
  latch.set({"ota_1", "1.0.1", "ota_0", "x", 1});
  CHECK(latch.flush([](const OtaRollbackEvent &) {}));
  CHECK_FALSE(latch.is_pending());
}

TEST_CASE(test_egress_debouncer_standalone_and_constants) {
  // 1. Verify timeouts constants
  CHECK_EQ(timeouts::DEFAULT_EGRESS_DEBOUNCE_MS, 1000u);
  CHECK_EQ(timeouts::POWER_FAULT_DEBOUNCE_MS, 2000u);
  CHECK_EQ(timeouts::BUS_LINK_DEBOUNCE_MS, 1000u);

  // 2. Verify event_keys wire literals
  CHECK_EQ(std::string(event_keys::MAC), "mac");
  CHECK_EQ(std::string(event_keys::EVENT), "event");
  CHECK_EQ(std::string(event_keys::FAILED_SLOT), "failed_slot");
  CHECK_EQ(std::string(event_keys::FAILED_VER), "failed_ver");
  CHECK_EQ(std::string(event_keys::REVERTED_SLOT), "reverted_slot");
  CHECK_EQ(std::string(event_keys::REASON), "reason");
  CHECK_EQ(std::string(event_keys::ROLLBACK_COUNT), "rollback_count");
  CHECK_EQ(std::string(event_keys::SLOT), "slot");
  CHECK_EQ(std::string(event_keys::UPTIME_S), "uptime_s");
  CHECK_EQ(std::string(event_keys::EXPECTED), "expected");
  CHECK_EQ(std::string(event_keys::DETECTED), "detected");
  CHECK_EQ(std::string(event_keys::DIP_MV), "dip_mv");
  CHECK_EQ(std::string(event_keys::SUPPLY_MV), "supply_mv");
  CHECK_EQ(std::string(event_keys::POLARITY_INVERTED), "polarity_inverted");
  CHECK_EQ(std::string(event_keys::BUS_STATUS), "bus_status");

  // 3. Verify event_defaults wire literals
  CHECK_EQ(std::string(event_defaults::SLOT_OTA_0), "ota_0");
  CHECK_EQ(std::string(event_defaults::SLOT_OTA_1), "ota_1");
  CHECK_EQ(std::string(event_defaults::UNKNOWN), "unknown");
  CHECK_EQ(std::string(event_defaults::BOOTLOOP_DETECTED), "bootloop_detected");
  CHECK_EQ(std::string(event_defaults::NOMINAL), "nominal");
  CHECK_EQ(std::string(event_defaults::ACTIVE), "active");
  CHECK_EQ(std::string(event_defaults::SYNCED), "synced");
  CHECK_EQ(std::string(event_defaults::HVAC_ONLINE), "hvac_online");
  CHECK_EQ(std::string(event_defaults::BOOL_TRUE), "true");
  CHECK_EQ(std::string(event_defaults::BOOL_FALSE), "false");

  // 4. Standalone EgressDebouncer default constructor and state transitions
  EgressDebouncer<int> debouncer;
  CHECK_EQ(debouncer.get_cooldown(), timeouts::DEFAULT_EGRESS_DEBOUNCE_MS);
  CHECK_FALSE(debouncer.is_initialized());
  CHECK_FALSE(debouncer.is_pending());

  int emitted_val = -1;
  auto emit_fn = [&](const int &val) { emitted_val = val; };

  // Leading-edge: first update at t=500 fires immediately
  bool fired = debouncer.update(10, 500, emit_fn);
  CHECK(fired);
  CHECK_EQ(emitted_val, 10);
  CHECK(debouncer.is_initialized());
  CHECK_FALSE(debouncer.is_pending());

  // Chatter within 1000ms cooldown (t=800): latched, not emitted
  fired = debouncer.update(20, 800, emit_fn);
  CHECK_FALSE(fired);
  CHECK_EQ(emitted_val, 10);
  CHECK(debouncer.is_pending());
  CHECK_EQ(debouncer.get_pending_state(), 20);

  // Bounce back to 10 at t=900: candidate matches emitted -> pending cancelled!
  fired = debouncer.update(10, 900, emit_fn);
  CHECK_FALSE(fired);
  CHECK_FALSE(debouncer.is_pending());

  // Update to 30 at t=1100 (still within cooldown < 1500ms): latched
  fired = debouncer.update(30, 1100, emit_fn);
  CHECK_FALSE(fired);
  CHECK(debouncer.is_pending());

  // Loop before expiration (t=1499): remains latched
  bool flushed = debouncer.loop(1499, emit_fn);
  CHECK_FALSE(flushed);
  CHECK_EQ(emitted_val, 10);

  // Loop after expiration (t=1501 >= 500 + 1000): flushed
  flushed = debouncer.loop(1501, emit_fn);
  CHECK(flushed);
  CHECK_EQ(emitted_val, 30);
  CHECK_FALSE(debouncer.is_pending());
  CHECK_EQ(debouncer.get_emitted_state(), 30);

  // Reset
  debouncer.reset();
  CHECK_FALSE(debouncer.is_initialized());
  CHECK_FALSE(debouncer.is_pending());
}

TEST_CASE(test_lifecycle_rollback_detection_and_telemetry_slice) {
  // 1. Reset RTC and set rollback condition from previous crash
  test::reset_test_rtc();
  test::simulate_rollback_incident("ota_1", "v0.2.0", 2, 4);

  SystemLifecycle lifecycle;
  lifecycle.init();

  CHECK(lifecycle.is_ota_rolled_back());
  CHECK_EQ(std::string(lifecycle.get_state_name()), "Rollback Triggered");
  CHECK_EQ(lifecycle.get_failed_slot(), "ota_1");
  CHECK_EQ(lifecycle.get_failed_ver(), "v0.2.0");
  CHECK_EQ(lifecycle.get_rollback_count(), 2u);
  CHECK(OtaSlotManager::is_rollback_pending());

  // 2. Build telemetry slice captures rollback information cleanly
  SystemVerdict v;
  v.flash_status = "rolled_back";
  v.fail_reason = "ota_rollback_triggered";
  v.app_version = "1.0.0";
  v.running_slot = "ota_0";
  snprintf(v.commit, sizeof(v.commit), "abcdef1");

  OtaTelemetrySlice slice;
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
  auto writer = make_bounded_writer<256>(root, "ota");
  slice.serialize(writer);

  CHECK_EQ(root.get("flash_status"), "rolled_back");
  CHECK_EQ(root.get("fail_reason"), "ota_rollback_triggered");
  CHECK_EQ(root.get("running_slot"), "ota_0");
  CHECK_EQ(root.get("failed_slot"), "ota_1");
  CHECK_EQ(root.get("failed_ver"), "v0.2.0");
  CHECK_EQ(root.get("rollback_cnt"), "2");

  // Clean up state
  OtaSlotManager::acknowledge_rollback_alert();
  CHECK_FALSE(OtaSlotManager::is_rollback_pending());
  test::reset_test_rtc();
}

TEST_CASE(test_event_dispatcher_rollback_ack_callback_fires_on_flush) {
  EventDispatcher dispatcher;
  int acks = 0;
  dispatcher.set_event_sink([](const std::string &, const std::map<std::string, std::string> &) {});
  dispatcher.set_rollback_ack_callback([&]() { acks++; });

  // Latched while offline: no acknowledgment yet
  dispatcher.dispatch_rollback({"ota_1", "1.0.1", "ota_0", "bootloop", 1});
  CHECK_EQ(acks, 0);

  // Client connects: latch flushes and the injected acknowledgment fires exactly once
  dispatcher.on_client_connected();
  CHECK_EQ(acks, 1);
  dispatcher.on_client_connected();
  CHECK_EQ(acks, 1);
}
