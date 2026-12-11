#include "framework/test_framework.h"
#include "test_helpers.h"
#include "modules/events/event_dispatcher.h"
#include "modules/events/openhvac_events.h"
#include "modules/lifecycle/ota_slot_manager.h"
#include "modules/lifecycle/system_rtc_store.h"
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
  CHECK_EQ(captured_events[0].second.at("hvac_disabled"), "true");  // the HVAC library is not running in Safe Recovery

  // 3. Device survives 30s in Safe Recovery with the client still connected: dispatches safe_recovery_cleared
  dispatcher.set_connection_predicate([]() { return true; });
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

// BusStatusEvent{status, hvac_online, latency_ms, reason}
static BusStatusEvent bus_evt(const char *status, bool online, const char *reason, uint16_t latency = 0) {
  BusStatusEvent e;
  e.status = status;
  e.hvac_online = online;
  e.latency_ms = latency;
  e.reason = reason;
  return e;
}

TEST_CASE(test_event_dispatcher_bus_status_edge_trigger_and_previous) {
  openhvac_test::set_millis(1000);
  EventDispatcher dispatcher;
  dispatcher.set_bus_status_cooldown(1000);

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured_events;
  dispatcher.set_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    captured_events.emplace_back(event, data);
  });

  // First transition after boot grace: cable disconnected at t=1000. `previous` starts at boot_grace.
  dispatcher.dispatch_bus_status(bus_evt("cable_disconnected", false, "bus_silent"), 1000);
  CHECK_EQ(captured_events.size(), 1u);
  CHECK_EQ(captured_events[0].second.at("event"), "bus_status_changed");
  CHECK_EQ(captured_events[0].second.at("status"), "cable_disconnected");
  CHECK_EQ(captured_events[0].second.at("previous"), "boot_grace");
  CHECK_EQ(captured_events[0].second.at("hvac_online"), "false");
  CHECK_EQ(captured_events[0].second.at("reason"), "bus_silent");
  CHECK_EQ(captured_events[0].second.at("latency_ms"), "0");

  // Duplicate suppressed
  dispatcher.dispatch_bus_status(bus_evt("cable_disconnected", false, "bus_silent"), 2050);
  CHECK_EQ(captured_events.size(), 1u);

  // The AC answers: synced + online. `previous` is the LAST SENT status.
  dispatcher.dispatch_bus_status(bus_evt("synced", true, "active", 42), 2100);
  CHECK_EQ(captured_events.size(), 2u);
  CHECK_EQ(captured_events[1].second.at("status"), "synced");
  CHECK_EQ(captured_events[1].second.at("previous"), "cable_disconnected");
  CHECK_EQ(captured_events[1].second.at("hvac_online"), "true");
  CHECK_EQ(captured_events[1].second.at("latency_ms"), "42");
  CHECK_EQ(std::string(dispatcher.last_sent_bus_status()), "synced");

  // Only the latency changes: never an event.
  dispatcher.dispatch_bus_status(bus_evt("synced", true, "active", 90), 3300);
  CHECK_EQ(captured_events.size(), 2u);
  CHECK_FALSE(dispatcher.has_pending_bus_status());

  // Only hvac_online changes: an event whose `previous` equals `status`.
  dispatcher.dispatch_bus_status(bus_evt("synced", false, "active", 90), 3400);
  CHECK_EQ(captured_events.size(), 3u);
  CHECK_EQ(captured_events[2].second.at("previous"), "synced");
  CHECK_EQ(captured_events[2].second.at("status"), "synced");
  CHECK_EQ(captured_events[2].second.at("hvac_online"), "false");

  // Classified framing fault and protocol mismatch carry their reason
  dispatcher.dispatch_bus_status(bus_evt("noisy", false, "framing_fault"), 4500);
  CHECK_EQ(captured_events.size(), 4u);
  CHECK_EQ(captured_events[3].second.at("status"), "noisy");
  CHECK_EQ(captured_events[3].second.at("reason"), "framing_fault");
  dispatcher.dispatch_bus_status(bus_evt("protocol_mismatch", false, "protocol_mismatch"), 5600);
  CHECK_EQ(captured_events.size(), 5u);
  CHECK_EQ(captured_events[4].second.at("previous"), "noisy");
}

TEST_CASE(test_event_dispatcher_bus_status_rate_limiter_and_trailing_settled_latch) {
  openhvac_test::set_millis(1000);
  EventDispatcher dispatcher;
  dispatcher.set_bus_status_cooldown(1000);

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured_events;
  dispatcher.set_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    captured_events.emplace_back(event, data);
  });

  // 1. Initial link up at t=1000: leading-edge fires immediately (0ms latency)
  dispatcher.dispatch_bus_status(bus_evt("synced", true, "active"), 1000);
  CHECK_EQ(captured_events.size(), 1u);
  CHECK_EQ(captured_events[0].second.at("event"), "bus_status_changed");
  CHECK_FALSE(dispatcher.has_pending_bus_status());

  // 2. Loose cable chatter within the 1000ms cooldown: t=1200 disconnected -> latched, NOT fired immediately
  dispatcher.dispatch_bus_status(bus_evt("cable_disconnected", false, "bus_silent"), 1200);
  CHECK_EQ(captured_events.size(), 1u);
  CHECK(dispatcher.has_pending_bus_status());

  // t=1400 connected again -> candidate matches the emitted state -> cancelled
  dispatcher.dispatch_bus_status(bus_evt("synced", true, "active"), 1400);
  CHECK_EQ(captured_events.size(), 1u);
  CHECK_FALSE(dispatcher.has_pending_bus_status());

  // t=1600 disconnected again -> latched
  dispatcher.dispatch_bus_status(bus_evt("cable_disconnected", false, "cable_disconnected"), 1600);
  CHECK_EQ(captured_events.size(), 1u);
  CHECK(dispatcher.has_pending_bus_status());

  // 3. Loop at t=1800 (cooldown not expired): remains latched
  dispatcher.loop(1800);
  CHECK_EQ(captured_events.size(), 1u);
  CHECK(dispatcher.has_pending_bus_status());

  // 4. Cooldown window expires at t=2005: the settled state goes out, once
  dispatcher.loop(2005);
  CHECK_EQ(captured_events.size(), 2u);
  CHECK_EQ(captured_events[1].second.at("status"), "cable_disconnected");
  CHECK_EQ(captured_events[1].second.at("previous"), "synced");
  CHECK_EQ(captured_events[1].second.at("reason"), "cable_disconnected");
  CHECK_FALSE(dispatcher.has_pending_bus_status());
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
  CHECK_EQ(captured_events[0].second.at("newest_known"), "rev1_0");
  CHECK_EQ(captured_events[0].second.count("expected"), 0u);
  CHECK_EQ(captured_events[0].second.at("detected"), "rev2_0_future");
}

TEST_CASE(test_event_dispatcher_channel_isolation_zero_priority_inversion) {
  openhvac_test::set_millis(1000);
  EventDispatcher dispatcher;
  dispatcher.set_power_fault_cooldown(2000);
  dispatcher.set_bus_status_cooldown(1000);

  std::vector<std::pair<std::string, std::map<std::string, std::string>>> captured_events;
  dispatcher.set_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    captured_events.emplace_back(event, data);
  });

  // 1. Bus status event fires at t=1000
  dispatcher.dispatch_bus_status(bus_evt("cable_disconnected", false, "cable_disconnected"), 1000);
  CHECK_EQ(captured_events.size(), 1u);
  CHECK_EQ(captured_events[0].second.at("event"), "bus_status_changed");

  // 2. Critical power fault triggers at t=1005 (only 5ms later):
  // Must NOT be blocked or delayed by the recent bus link event!
  dispatcher.dispatch_power_fault({true, -400, 2900, "undervoltage"}, 1005);
  CHECK_EQ(captured_events.size(), 2u);
  CHECK_EQ(captured_events[1].second.at("event"), "power_fault_triggered");
  CHECK_EQ(captured_events[1].second.at("reason"), "undervoltage");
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
  CHECK_FALSE(dispatcher.has_pending_bus_status());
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
  dispatcher.dispatch_profile_mismatch({"rev1_0", "rev2_0"});
  CHECK(dispatcher.has_pending_rollback());
  CHECK(dispatcher.has_pending_profile_mismatch());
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
  CHECK_FALSE(dispatcher.has_pending_profile_mismatch());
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
  CHECK_EQ(timeouts::BUS_STATUS_DEBOUNCE_MS, 1000u);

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
  CHECK_EQ(std::string(event_keys::NEWEST_KNOWN), "newest_known");
  CHECK_EQ(std::string(event_keys::DETECTED), "detected");
  CHECK_EQ(std::string(event_keys::DIP_MV), "dip_mv");
  CHECK_EQ(std::string(event_keys::SUPPLY_MV), "supply_mv");
  CHECK_EQ(std::string(event_keys::STATUS), "status");
  CHECK_EQ(std::string(event_keys::PREVIOUS), "previous");

  // 3. Verify event_defaults wire literals
  CHECK_EQ(std::string(event_defaults::SLOT_OTA_0), "ota_0");
  CHECK_EQ(std::string(event_defaults::SLOT_OTA_1), "ota_1");
  CHECK_EQ(std::string(event_defaults::UNKNOWN), "unknown");
  CHECK_EQ(std::string(event_defaults::BOOTLOOP_DETECTED), "bootloop_detected");
  CHECK_EQ(std::string(event_defaults::NOMINAL), "nominal");
  CHECK_EQ(std::string(event_defaults::ACTIVE), "active");
  CHECK_EQ(std::string(event_defaults::SYNCED), "synced");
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

// ------------------------------------------------------------------------------
// WP-ID-1a
// ------------------------------------------------------------------------------

// Flush order is chronological: a client that subscribes after the seal must see ota_trial_started BEFORE
// flash_stability_sealed (the old order sent the seal first), and the brand-switch recipe event last.
TEST_CASE(test_event_dispatcher_flush_order_is_chronological) {
  EventDispatcher dispatcher;
  std::vector<std::string> order;
  dispatcher.set_checked_event_sink([&](const std::string &, const std::map<std::string, std::string> &data) {
    order.push_back(data.at("event"));
    return true;
  });
  dispatcher.set_device_boot_provider([](EventPayload &p) { p.put("boot_id", "0123456789abcdef"); });

  // Dispatch in the scrambled order a real boot plus an early commit would use; everything is offline.
  RecipeChangedEvent switched;
  switched.source = "brand_switch";
  dispatcher.dispatch_recipe_changed(switched);
  dispatcher.dispatch_trial_extended({});
  dispatcher.dispatch_stability_sealed({30000, "ota_1"});
  dispatcher.dispatch_ota_rejected_after_reboot({"no_descriptor", "none", "mitsubishi"});
  dispatcher.dispatch_profile_mismatch({"rev1_0", "rev2_0"});
  dispatcher.dispatch_trial_started({"ota_1", "0.1.0", 30, 1});
  dispatcher.dispatch_safe_recovery_cleared({"ota_0", 30});
  dispatcher.dispatch_safe_recovery_entered({"ota_0", 3, "panic", true});
  dispatcher.dispatch_rollback({"ota_1", "0.0.9", "ota_0", "reset_during_trial", 1});
  CHECK_EQ(order.size(), 0u);

  dispatcher.on_client_connected();
  // trial_extended is dropped by the seal (it would announce the absence of a commit that happened)
  const std::vector<std::string> expected = {"device_boot",       "ota_rollback",     "safe_recovery_entered",
                                             "ota_trial_started", "profile_mismatch", "ota_rejected",
                                             "safe_recovery_cleared", "flash_stability_sealed", "recipe_changed"};
  CHECK_EQ(order.size(), expected.size());
  for (size_t i = 0; i < expected.size() && i < order.size(); i++) {
    CHECK_EQ(order[i], expected[i]);
  }
  CHECK_FALSE(dispatcher.has_pending_boot_alerts());
}

// Sealed and trial_started both pending, client connected but not subscribed yet: nothing is sent, nothing is marked
// delivered; once subscribed, trial_started still goes out before the seal (checked delivery unchanged).
TEST_CASE(test_event_dispatcher_trial_started_precedes_sealed_through_retries) {
  EventDispatcher dispatcher;
  bool subscribed = false;
  std::vector<std::string> order;
  dispatcher.set_connection_predicate([]() { return true; });
  dispatcher.set_checked_event_sink([&](const std::string &, const std::map<std::string, std::string> &data) {
    if (!subscribed) {
      return false;
    }
    order.push_back(data.at("event"));
    return true;
  });

  dispatcher.dispatch_stability_sealed({30000, "ota_1"});
  dispatcher.dispatch_trial_started({"ota_1", "0.1.0", 30, 1});
  dispatcher.loop(1000);
  CHECK_EQ(order.size(), 0u);
  CHECK(dispatcher.has_pending_trial_started());
  CHECK(dispatcher.has_pending_stability());

  subscribed = true;
  dispatcher.loop(1600);
  CHECK_EQ(order.size(), 2u);
  CHECK_EQ(order[0], "ota_trial_started");
  CHECK_EQ(order[1], "flash_stability_sealed");
}

// One bus_status_changed per transition: the first RX of a boot used to feed the debouncer twice (reasons hvac_online and
// active). The core feeds it from the bus state machine only; the same BusStatusEvent twice is one event.
TEST_CASE(test_event_dispatcher_bus_status_same_state_twice_is_one_event) {
  EventDispatcher dispatcher;
  dispatcher.set_bus_status_cooldown(1000);
  std::vector<std::map<std::string, std::string>> events;
  dispatcher.set_checked_event_sink([&](const std::string &, const std::map<std::string, std::string> &data) {
    events.push_back(data);
    return true;
  });

  dispatcher.dispatch_bus_status(bus_evt("synced", true, "active"), 1000);
  dispatcher.dispatch_bus_status(bus_evt("synced", true, "active"), 1010);
  dispatcher.dispatch_bus_status(bus_evt("synced", true, "active"), 3000);
  dispatcher.loop(5000);
  CHECK_EQ(events.size(), 1u);
  CHECK_EQ(events[0].at("event"), "bus_status_changed");
  CHECK_EQ(events[0].at("reason"), "active");
  CHECK_FALSE(dispatcher.has_pending_bus_status());
}

// A state that was not delivered (no subscribed client) is not marked as emitted: it stays pending, is retried at the
// cooldown spacing, and the newest settled state is what finally reaches the client, with `previous` = what the client
// last received (nothing yet: boot_grace).
TEST_CASE(test_event_dispatcher_bus_status_undelivered_state_is_retried_not_marked_emitted) {
  EventDispatcher dispatcher;
  dispatcher.set_bus_status_cooldown(1000);
  bool subscribed = false;
  int attempts = 0;
  std::vector<std::map<std::string, std::string>> events;
  dispatcher.set_checked_event_sink([&](const std::string &, const std::map<std::string, std::string> &data) {
    attempts++;
    if (!subscribed) {
      return false;
    }
    events.push_back(data);
    return true;
  });

  // Leading edge, but nobody is subscribed: attempted, not delivered, still pending.
  dispatcher.dispatch_bus_status(bus_evt("synced", true, "active"), 1000);
  CHECK_EQ(attempts, 1);
  CHECK_EQ(events.size(), 0u);
  CHECK(dispatcher.has_pending_bus_status());

  // Same state again and ticks inside the cooldown: no new attempt (no flood).
  dispatcher.dispatch_bus_status(bus_evt("synced", true, "active"), 1100);
  dispatcher.loop(1500);
  CHECK_EQ(attempts, 1);

  // One cooldown after the attempt: retried, still not delivered.
  dispatcher.loop(2000);
  CHECK_EQ(attempts, 2);
  CHECK(dispatcher.has_pending_bus_status());

  // The bus drops while undelivered: the pending state is replaced by the newest one.
  dispatcher.dispatch_bus_status(bus_evt("cable_disconnected", false, "bus_silent"), 2200);
  CHECK_EQ(attempts, 2);

  // Client subscribes: the next retry delivers the CURRENT state, once.
  subscribed = true;
  dispatcher.loop(3000);
  CHECK_EQ(events.size(), 1u);
  CHECK_EQ(events[0].at("event"), "bus_status_changed");
  CHECK_EQ(events[0].at("status"), "cable_disconnected");
  CHECK_EQ(events[0].at("previous"), "boot_grace");
  CHECK_EQ(events[0].at("reason"), "bus_silent");
  CHECK_FALSE(dispatcher.has_pending_bus_status());
  dispatcher.loop(9000);
  CHECK_EQ(events.size(), 1u);

  // And a later real transition still goes out immediately.
  dispatcher.dispatch_bus_status(bus_evt("synced", true, "active"), 9100);
  CHECK_EQ(events.size(), 2u);
  CHECK_EQ(events[1].at("status"), "synced");
  CHECK_EQ(events[1].at("previous"), "cable_disconnected");
}

TEST_CASE(test_egress_debouncer_undelivered_attempt_stays_pending) {
  EgressDebouncer<int> debouncer(1000);
  bool deliver = false;
  int sent = -1;
  auto emit_fn = [&](const int &v) {
    if (deliver) {
      sent = v;
    }
    return deliver;
  };
  CHECK_FALSE(debouncer.update(7, 100, emit_fn));
  CHECK_FALSE(debouncer.is_initialized());  // nothing was delivered, so no baseline exists
  CHECK(debouncer.is_pending());
  CHECK_FALSE(debouncer.loop(500, emit_fn));  // inside the cooldown since the attempt
  deliver = true;
  CHECK(debouncer.loop(1100, emit_fn));
  CHECK_EQ(sent, 7);
  CHECK(debouncer.is_initialized());
  CHECK_EQ(debouncer.get_emitted_state(), 7);
  CHECK_FALSE(debouncer.is_pending());
}

TEST_CASE(test_event_dispatcher_ota_failed_is_immediate_and_not_latched) {
  EventDispatcher dispatcher;
  std::vector<std::map<std::string, std::string>> events;
  dispatcher.set_event_sink([&](const std::string &name, const std::map<std::string, std::string> &data) {
    CHECK_EQ(name, HA_OPENHVAC_EVENT_NAME);
    events.push_back(data);
  });

  OtaFailedEvent evt;
  evt.stage = "verify";
  evt.reason = "md5_mismatch";
  evt.progress_pct = 100;
  evt.has_progress = true;
  dispatcher.dispatch_ota_failed(evt);
  CHECK_EQ(events.size(), 1u);
  CHECK_EQ(events[0].at("event"), "ota_failed");
  CHECK_EQ(events[0].at("stage"), "verify");
  CHECK_EQ(events[0].at("reason"), "md5_mismatch");
  CHECK_EQ(events[0].at("progress_pct"), "100");
  CHECK_FALSE(dispatcher.has_pending_boot_alerts());

  // No transfer data seen: the key is absent, not 0.
  OtaFailedEvent early;
  early.stage = "prepare";
  early.reason = "not_enough_space";
  dispatcher.dispatch_ota_failed(early);
  CHECK_EQ(events.size(), 2u);
  CHECK_EQ(events[1].count("progress_pct"), 0u);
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
  CHECK(RtcStateStore::is_alert_pending());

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
  slice.rollback_count = RtcStateStore::rollback_count();
  slice.rollback_pending = RtcStateStore::is_alert_pending();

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
  RtcStateStore::acknowledge_alert();
  CHECK_FALSE(RtcStateStore::is_alert_pending());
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

// ------------------------------------------------------------------------------
// safe_recovery_cleared is latched like safe_recovery_entered
// ------------------------------------------------------------------------------

namespace {

// A client that can be absent, or connected with or without an action subscription; `order` holds what it received.
struct RecoveryClient {
  bool connected{false};
  bool subscribed{true};
  std::string reject_once;  // the next send of this event fails, every later one succeeds
  std::vector<std::string> order;

  void attach(EventDispatcher &d) {
    d.set_connection_predicate([this]() { return this->connected; });
    d.set_checked_event_sink([this](const std::string &, const std::map<std::string, std::string> &data) {
      if (!this->connected || !this->subscribed) {
        return false;
      }
      if (data.at("event") == this->reject_once) {
        this->reject_once.clear();
        return false;
      }
      this->order.push_back(data.at("event"));
      return true;
    });
  }

  void expect(const std::vector<std::string> &expected) const {
    CHECK_EQ(this->order.size(), expected.size());
    for (size_t i = 0; i < expected.size() && i < this->order.size(); i++) {
      CHECK_EQ(this->order[i], expected[i]);
    }
  }
};

}  // namespace

// Safe Recovery ends before Home Assistant ever connected: it must learn both, entered first.
TEST_CASE(test_event_dispatcher_recovery_cleared_before_any_client_connects) {
  EventDispatcher dispatcher;
  RecoveryClient ha;
  ha.attach(dispatcher);
  dispatcher.set_device_boot_provider([](EventPayload &p) { p.put("boot_id", "0123456789abcdef"); });

  dispatcher.dispatch_safe_recovery_entered({"ota_0", 3, "panic", true});
  dispatcher.dispatch_safe_recovery_cleared({"ota_0", 30});
  dispatcher.loop(31000);
  ha.expect({});
  CHECK(dispatcher.has_pending_safe_recovery());
  CHECK(dispatcher.has_pending_safe_recovery_cleared());
  CHECK_EQ(dispatcher.get_pending_safe_recovery_cleared().uptime_s, 30u);

  ha.connected = true;
  dispatcher.on_client_connected();
  ha.expect({"device_boot", "safe_recovery_entered", "safe_recovery_cleared"});
  CHECK_FALSE(dispatcher.has_pending_boot_alerts());
}

// Home Assistant got "entered", dropped off, and Safe Recovery ended meanwhile: "cleared" arrives on reconnect, once.
TEST_CASE(test_event_dispatcher_recovery_cleared_while_disconnected_is_delivered_once) {
  EventDispatcher dispatcher;
  RecoveryClient ha;
  ha.attach(dispatcher);

  ha.connected = true;
  dispatcher.dispatch_safe_recovery_entered({"ota_0", 3, "panic", true});
  ha.expect({"safe_recovery_entered"});

  ha.connected = false;
  dispatcher.dispatch_safe_recovery_cleared({"ota_0", 30});
  dispatcher.loop(31000);
  ha.expect({"safe_recovery_entered"});
  CHECK(dispatcher.has_pending_boot_alerts());  // loop() keeps retrying on this

  ha.connected = true;
  dispatcher.loop(32000);
  ha.expect({"safe_recovery_entered", "safe_recovery_cleared"});
  CHECK_FALSE(dispatcher.has_pending_safe_recovery_cleared());

  dispatcher.loop(33000);
  ha.connected = false;
  dispatcher.loop(34000);
  ha.connected = true;
  dispatcher.on_client_connected();
  ha.expect({"safe_recovery_entered", "safe_recovery_cleared"});
}

// Connected but not subscribed yet: neither is lost, and the retry sends them in order.
TEST_CASE(test_event_dispatcher_recovery_cleared_waits_for_the_subscription) {
  EventDispatcher dispatcher;
  RecoveryClient ha;
  ha.attach(dispatcher);
  ha.connected = true;
  ha.subscribed = false;

  dispatcher.dispatch_safe_recovery_entered({"ota_0", 3, "panic", true});
  dispatcher.dispatch_safe_recovery_cleared({"ota_0", 30});
  dispatcher.loop(31000);
  ha.expect({});
  CHECK(dispatcher.has_pending_safe_recovery());
  CHECK(dispatcher.has_pending_safe_recovery_cleared());

  ha.subscribed = true;
  dispatcher.loop(31600);
  ha.expect({"safe_recovery_entered", "safe_recovery_cleared"});
  CHECK_FALSE(dispatcher.has_pending_boot_alerts());
}

// The send of "entered" fails while the very next send would succeed (a failed latch does not stop the flush):
// "cleared" must not overtake it.
TEST_CASE(test_event_dispatcher_recovery_cleared_never_overtakes_a_failed_entered) {
  EventDispatcher dispatcher;
  RecoveryClient ha;
  ha.attach(dispatcher);
  dispatcher.dispatch_safe_recovery_entered({"ota_0", 3, "panic", true});  // offline

  ha.connected = true;
  ha.reject_once = "safe_recovery_entered";
  dispatcher.dispatch_safe_recovery_cleared({"ota_0", 30});
  ha.expect({});
  CHECK(dispatcher.has_pending_safe_recovery());
  CHECK(dispatcher.has_pending_safe_recovery_cleared());

  dispatcher.loop(31000);
  ha.expect({"safe_recovery_entered", "safe_recovery_cleared"});
  CHECK_FALSE(dispatcher.has_pending_boot_alerts());
}

// A subscribed client gets "cleared" at once and never again; reset() drops a pending one.
TEST_CASE(test_event_dispatcher_recovery_cleared_is_immediate_when_subscribed_and_never_resent) {
  EventDispatcher dispatcher;
  RecoveryClient ha;
  ha.attach(dispatcher);
  ha.connected = true;

  dispatcher.dispatch_safe_recovery_cleared({"ota_0", 30});
  ha.expect({"safe_recovery_cleared"});
  CHECK_FALSE(dispatcher.has_pending_safe_recovery_cleared());

  dispatcher.loop(31000);
  dispatcher.loop(32000);
  dispatcher.on_client_connected();
  ha.expect({"safe_recovery_cleared"});

  ha.connected = false;
  dispatcher.dispatch_safe_recovery_cleared({"ota_0", 30});
  CHECK(dispatcher.has_pending_safe_recovery_cleared());
  dispatcher.reset();
  CHECK_FALSE(dispatcher.has_pending_safe_recovery_cleared());
}
