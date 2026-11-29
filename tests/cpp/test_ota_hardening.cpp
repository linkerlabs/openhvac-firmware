// WP-OTA-1: OTA hardening. Wi-Fi gate of the probation, seal on OTA start, slot-swap refusal during a trial, OTA transport
// gate, and the rollback event surviving a reboot until it was delivered.
#include "framework/test_framework.h"
#include "test_helpers.h"
#include "esphome/core/hal.h"
#include "modules/events/event_dispatcher.h"
#include "modules/events/openhvac_events.h"
#include "modules/lifecycle/boot_qualifier.h"
#include "modules/lifecycle/ota_slot_manager.h"
#include "modules/lifecycle/system_lifecycle.h"
#include "modules/lifecycle/wifi_gate.h"
#include <map>
#include <string>
#include <utility>
#include <vector>

using namespace esphome::openhvac_core;

namespace {

constexpr uint8_t REASON_AUTH_FAIL = 202;
constexpr uint8_t REASON_4WAY_HANDSHAKE_TIMEOUT = 15;
constexpr uint8_t REASON_HANDSHAKE_TIMEOUT = 204;
constexpr uint8_t REASON_NO_AP_FOUND = 201;
constexpr uint8_t REASON_BEACON_TIMEOUT = 200;

WifiGateEvidence evidence(bool connected, bool own_known, bool scan_seen, bool own_seen, uint16_t aps, uint8_t reason,
                          bool driver_ok = true) {
  WifiGateEvidence e;
  e.connected = connected;
  e.driver_ok = driver_ok;
  e.own_ssid_known = own_known;
  e.scan_seen = scan_seen;
  e.own_ssid_seen = own_seen;
  e.ap_count = aps;
  e.last_reason = reason;
  return e;
}

BootQualificationMetrics healthy(uint32_t uptime_ms) {
  BootQualificationMetrics m{};
  m.uptime_ms = uptime_ms;
  m.ota_component_ready = true;
  m.wifi_component_ready = false;
  m.max_loop_delta_ms = 10;
  m.min_free_dram = ota_constants::MIN_FREE_DRAM + 1000;
  m.largest_free_block = ota_constants::MIN_LARGEST_BLOCK + 1000;
  m.stack_headroom_bytes = ota_constants::MIN_STACK_HEADROOM + 500;
  return m;
}

// A lifecycle that is on trial (RTC latch armed), with a stability callback that records the sealed event.
struct TrialRig {
  SystemLifecycle sys;
  std::vector<StabilityQualifiedEvent> sealed;

  TrialRig() {
    test::reset_test_rtc();
    WifiGateObserver::reset();
    OtaSlotManager::arm_trial_rollback(0x00010000u);
    sys.init(0x2000u);
    sys.set_stability_callback([this](const StabilityQualifiedEvent &e) { this->sealed.push_back(e); });
  }
  ~TrialRig() {
    test::reset_test_rtc();
    WifiGateObserver::reset();
  }
};

}  // namespace

// ------------------------------------------------------------------------------
// Wi-Fi gate: pure verdict table
// ------------------------------------------------------------------------------

TEST_CASE(test_wrong_password_reason_class) {
  CHECK(is_wrong_password_reason(REASON_AUTH_FAIL));
  CHECK(is_wrong_password_reason(REASON_4WAY_HANDSHAKE_TIMEOUT));
  CHECK(is_wrong_password_reason(REASON_HANDSHAKE_TIMEOUT));
  CHECK_FALSE(is_wrong_password_reason(REASON_NO_AP_FOUND));
  CHECK_FALSE(is_wrong_password_reason(REASON_BEACON_TIMEOUT));
  CHECK_FALSE(is_wrong_password_reason(0));
}

TEST_CASE(test_wifi_gate_verdict_table) {
  // connected: commit
  CHECK(evaluate_wifi_gate(evidence(true, true, true, true, 10, 0)) == WifiGateVerdict::CONNECTED);
  CHECK(evaluate_wifi_gate(evidence(true, false, false, false, 0, 0)) == WifiGateVerdict::CONNECTED);
  // own SSID visible + wrong-password class: credentials changed, commit
  CHECK(evaluate_wifi_gate(evidence(false, true, true, true, 12, REASON_AUTH_FAIL)) == WifiGateVerdict::CREDENTIALS_CHANGED);
  CHECK(evaluate_wifi_gate(evidence(false, true, true, true, 12, REASON_4WAY_HANDSHAKE_TIMEOUT)) ==
        WifiGateVerdict::CREDENTIALS_CHANGED);
  CHECK(evaluate_wifi_gate(evidence(false, true, true, true, 12, REASON_HANDSHAKE_TIMEOUT)) ==
        WifiGateVerdict::CREDENTIALS_CHANGED);
  // own SSID visible, any other reason (or none): the firmware cannot associate, condemn
  CHECK(evaluate_wifi_gate(evidence(false, true, true, true, 12, REASON_BEACON_TIMEOUT)) == WifiGateVerdict::CANNOT_ASSOCIATE);
  CHECK(evaluate_wifi_gate(evidence(false, true, true, true, 1, 0)) == WifiGateVerdict::CANNOT_ASSOCIATE);
  // own SSID not visible, others visible: the router is away, the radio works
  CHECK(evaluate_wifi_gate(evidence(false, true, true, false, 7, REASON_NO_AP_FOUND)) == WifiGateVerdict::ROUTER_ABSENT);
  // nothing seen / driver not up / own SSID unknown: no evidence, neither commit nor condemn
  CHECK(evaluate_wifi_gate(evidence(false, true, true, false, 0, REASON_NO_AP_FOUND)) == WifiGateVerdict::NO_EVIDENCE);
  CHECK(evaluate_wifi_gate(evidence(false, true, false, false, 0, 0)) == WifiGateVerdict::NO_EVIDENCE);
  CHECK(evaluate_wifi_gate(evidence(false, true, true, true, 12, REASON_AUTH_FAIL, /*driver_ok=*/false)) ==
        WifiGateVerdict::NO_EVIDENCE);
  CHECK(evaluate_wifi_gate(evidence(false, false, true, false, 9, 0)) == WifiGateVerdict::NO_EVIDENCE);
}

TEST_CASE(test_wifi_gate_names_and_commit_set) {
  CHECK_EQ(std::string(wifi_gate_verdict_to_str(WifiGateVerdict::CONNECTED)), "connected");
  CHECK_EQ(std::string(wifi_gate_verdict_to_str(WifiGateVerdict::CREDENTIALS_CHANGED)), "credentials_changed");
  CHECK_EQ(std::string(wifi_gate_verdict_to_str(WifiGateVerdict::CANNOT_ASSOCIATE)), "wifi_cannot_associate");
  CHECK_EQ(std::string(wifi_gate_verdict_to_str(WifiGateVerdict::ROUTER_ABSENT)), "router_absent");
  CHECK_EQ(std::string(wifi_gate_verdict_to_str(WifiGateVerdict::NO_EVIDENCE)), "no_evidence");
  CHECK_EQ(std::string(wifi_gate_verdict_to_str(WifiGateVerdict::SETUP_AP_OK)), "setup_ap_ok");
  CHECK(wifi_gate_allows_commit(WifiGateVerdict::SETUP_AP_OK));
  CHECK(wifi_gate_allows_commit(WifiGateVerdict::CREDENTIALS_CHANGED));
  CHECK(wifi_gate_allows_commit(WifiGateVerdict::ROUTER_ABSENT));
  CHECK_FALSE(wifi_gate_allows_commit(WifiGateVerdict::CANNOT_ASSOCIATE));
  CHECK_FALSE(wifi_gate_allows_commit(WifiGateVerdict::NO_EVIDENCE));
  CHECK_FALSE(wifi_gate_allows_commit(WifiGateVerdict::CONNECTED));
}

TEST_CASE(test_wifi_gate_observer_collects_evidence) {
  WifiGateObserver::reset();
  CHECK(WifiGateObserver::install());
  WifiGateObserver::note_scan(11, true, true);
  WifiGateObserver::note_disconnect(REASON_AUTH_FAIL);
  WifiGateEvidence e = WifiGateObserver::snapshot(false);
  CHECK(e.scan_seen);
  CHECK(e.own_ssid_seen);
  CHECK(e.own_ssid_known);
  CHECK_EQ(static_cast<unsigned>(e.ap_count), 11u);
  CHECK_EQ(static_cast<unsigned>(e.last_reason), static_cast<unsigned>(REASON_AUTH_FAIL));
  CHECK(evaluate_wifi_gate(e) == WifiGateVerdict::CREDENTIALS_CHANGED);
  // The latest scan replaces the earlier one
  WifiGateObserver::note_scan(0, false, true);
  CHECK(evaluate_wifi_gate(WifiGateObserver::snapshot(false)) == WifiGateVerdict::NO_EVIDENCE);
  WifiGateObserver::reset();
}

// No STA credentials: the setup hotspot decides (table rows)
TEST_CASE(test_wifi_gate_setup_ap_rows) {
  auto unprovisioned = [](bool ap_active, bool ota_ok, bool driver_ok = true) {
    WifiGateEvidence e;
    e.sta_provisioned = false;
    e.ap_active = ap_active;
    e.ota_transport_ok = ota_ok;
    e.driver_ok = driver_ok;
    return e;
  };
  CHECK(evaluate_wifi_gate(unprovisioned(true, true)) == WifiGateVerdict::SETUP_AP_OK);
  CHECK(evaluate_wifi_gate(unprovisioned(false, true)) == WifiGateVerdict::NO_EVIDENCE);        // hotspot down: stay on trial
  CHECK(evaluate_wifi_gate(unprovisioned(true, false)) == WifiGateVerdict::NO_EVIDENCE);        // OTA transport gate failed
  CHECK(evaluate_wifi_gate(unprovisioned(true, true, false)) == WifiGateVerdict::NO_EVIDENCE);  // driver failed
  // Connected wins; provisioned devices never take the hotspot path
  WifiGateEvidence c = unprovisioned(true, true);
  c.connected = true;
  CHECK(evaluate_wifi_gate(c) == WifiGateVerdict::CONNECTED);
  WifiGateEvidence p = unprovisioned(true, true);
  p.sta_provisioned = true;
  CHECK(evaluate_wifi_gate(p) == WifiGateVerdict::NO_EVIDENCE);
}

// ------------------------------------------------------------------------------
// Qualification: the gate acts only at the probation ceiling
// ------------------------------------------------------------------------------

TEST_CASE(test_qualification_wifi_gate_acts_only_at_the_ceiling) {
  const uint32_t before = ota_constants::EXTENDED_PROBATION_MAX_MS - 1;
  const uint32_t at = ota_constants::EXTENDED_PROBATION_MAX_MS;

  BootQualificationMetrics m = healthy(before);
  m.wifi_gate = WifiGateVerdict::ROUTER_ABSENT;
  CHECK(evaluate_boot_qualification(m) == QualificationFailureReason::WIFI_COMPONENT_FAILED);  // keeps waiting
  m.wifi_gate = WifiGateVerdict::CANNOT_ASSOCIATE;
  CHECK(evaluate_boot_qualification(m) == QualificationFailureReason::WIFI_COMPONENT_FAILED);  // not yet condemned
  CHECK_FALSE(is_critical_qualification_failure(evaluate_boot_qualification(m)));

  m = healthy(at);
  m.wifi_gate = WifiGateVerdict::ROUTER_ABSENT;
  CHECK(evaluate_boot_qualification(m) == QualificationFailureReason::NONE);
  m.wifi_gate = WifiGateVerdict::CREDENTIALS_CHANGED;
  CHECK(evaluate_boot_qualification(m) == QualificationFailureReason::NONE);
  m.wifi_gate = WifiGateVerdict::CANNOT_ASSOCIATE;
  CHECK(evaluate_boot_qualification(m) == QualificationFailureReason::WIFI_CANNOT_ASSOCIATE);
  CHECK(is_critical_qualification_failure(QualificationFailureReason::WIFI_CANNOT_ASSOCIATE));
  m.wifi_gate = WifiGateVerdict::NO_EVIDENCE;
  CHECK(evaluate_boot_qualification(m) == QualificationFailureReason::WIFI_COMPONENT_FAILED);  // stays on trial
  CHECK_FALSE(is_critical_qualification_failure(QualificationFailureReason::WIFI_COMPONENT_FAILED));

  // A connection commits as early as the other gates allow, whatever the gate says
  m = healthy(ota_constants::PROBATION_MS);
  m.wifi_component_ready = true;
  m.wifi_gate = WifiGateVerdict::CONNECTED;
  CHECK(evaluate_boot_qualification(m) == QualificationFailureReason::NONE);

  // The other gates still veto a Wi-Fi commit
  m = healthy(at);
  m.wifi_gate = WifiGateVerdict::ROUTER_ABSENT;
  m.min_free_dram = 1000;
  CHECK(evaluate_boot_qualification(m) == QualificationFailureReason::DRAM_STARVATION);
}

TEST_CASE(test_ota_transport_gate_requires_a_live_ota_component) {
  CHECK(is_ota_transport_ready(true, false, true));
  CHECK_FALSE(is_ota_transport_ready(false, false, true));  // no OTA component in the build
  CHECK_FALSE(is_ota_transport_ready(true, true, true));    // marked failed (socket creation / bind / listen)
  CHECK_FALSE(is_ota_transport_ready(true, false, false));  // setup not complete
}

// ------------------------------------------------------------------------------
// Lifecycle: the Wi-Fi gate end to end (poll_runtime)
// ------------------------------------------------------------------------------

TEST_CASE(test_lifecycle_router_absent_commits_at_the_ceiling) {
  TrialRig rig;
  WifiGateObserver::note_scan(9, false, true);  // other APs visible, ours is not
  WifiGateObserver::note_disconnect(REASON_NO_AP_FOUND);

  rig.sys.poll_runtime(35000, true, false);
  CHECK_FALSE(rig.sys.is_boot_marked_stable());  // before the ceiling only a connection commits
  rig.sys.poll_runtime(294000, true, false);
  CHECK_FALSE(rig.sys.is_boot_marked_stable());
  CHECK(OtaSlotManager::is_trial_active());

  rig.sys.poll_runtime(300000, true, false);
  CHECK(rig.sys.is_boot_marked_stable());
  CHECK_EQ(rig.sys.get_state(), LifecycleState::COMMITTED_STABLE);
  CHECK_EQ(std::string(rig.sys.get_seal_reason()), "router_absent");
  CHECK_FALSE(OtaSlotManager::is_trial_active());
  CHECK_EQ(rig.sealed.size(), 1u);
  CHECK_EQ(std::string(rig.sealed[0].reason), "router_absent");
  CHECK_EQ(std::string(rig.sealed[0].wifi_gate), "router_absent");
  const LifecycleSnapshot snap = rig.sys.snapshot();
  CHECK_EQ(std::string(snap.seal_reason), "router_absent");
  CHECK_EQ(std::string(snap.wifi_gate), "router_absent");
  CHECK_EQ(static_cast<unsigned>(snap.wifi_aps), 9u);
  CHECK_FALSE(snap.wifi_own_ssid_seen);
}

TEST_CASE(test_lifecycle_credentials_changed_commits_at_the_ceiling) {
  TrialRig rig;
  WifiGateObserver::note_scan(14, true, true);
  WifiGateObserver::note_disconnect(REASON_4WAY_HANDSHAKE_TIMEOUT);
  rig.sys.poll_runtime(35000, true, false);
  rig.sys.poll_runtime(300000, true, false);
  CHECK(rig.sys.is_boot_marked_stable());
  CHECK_EQ(std::string(rig.sys.get_seal_reason()), "credentials_changed");
  CHECK_EQ(rig.sealed.size(), 1u);
}

TEST_CASE(test_lifecycle_cannot_associate_condemns_at_the_ceiling) {
  TrialRig rig;
  WifiGateObserver::note_scan(14, true, true);  // our SSID is right there
  WifiGateObserver::note_disconnect(REASON_BEACON_TIMEOUT);
  rig.sys.poll_runtime(35000, true, false);
  CHECK_FALSE(rig.sys.is_ota_rolled_back());
  rig.sys.poll_runtime(300000, true, false);
  CHECK(rig.sys.is_ota_rolled_back());
  CHECK_FALSE(rig.sys.is_boot_marked_stable());
  CHECK_EQ(rig.sys.get_state(), LifecycleState::ROLLBACK_TRIGGERED);
  CHECK(OtaSlotManager::is_rollback_pending());
  CHECK_EQ(rig.sealed.size(), 0u);
  // The old image reports the cause the trial image recorded
  SystemLifecycle golden;
  golden.init(0x1000u);
  CHECK(golden.is_ota_rolled_back());
  CHECK_EQ(golden.get_rollback_reason(), "wifi_cannot_associate");
}

TEST_CASE(test_lifecycle_no_evidence_stays_on_trial_until_wifi_works) {
  TrialRig rig;
  // The radio saw nothing at all
  rig.sys.poll_runtime(35000, true, false);
  rig.sys.poll_runtime(300000, true, false);
  rig.sys.poll_runtime(900000, true, false);
  CHECK_FALSE(rig.sys.is_boot_marked_stable());
  CHECK_FALSE(rig.sys.is_ota_rolled_back());
  CHECK(OtaSlotManager::is_trial_active());
  CHECK_EQ(std::string(rig.sys.snapshot().wifi_gate), "no_evidence");
  // Wi-Fi comes up later: committed at once
  rig.sys.poll_runtime(905000, true, true);
  CHECK(rig.sys.is_boot_marked_stable());
  CHECK_EQ(std::string(rig.sys.get_seal_reason()), "probation_passed");
  CHECK_EQ(std::string(rig.sealed[0].wifi_gate), "connected");
}

TEST_CASE(test_lifecycle_setup_ap_commits_without_credentials) {
  TrialRig rig;
  WifiGateObserver::note_setup_ap(/*sta_provisioned=*/false, /*ap_active=*/false);
  rig.sys.poll_runtime(35000, true, false);
  CHECK_FALSE(rig.sys.is_boot_marked_stable());  // hotspot not up: stays on trial
  CHECK_EQ(std::string(rig.sys.snapshot().wifi_gate), "no_evidence");
  WifiGateObserver::note_setup_ap(false, true);
  CHECK_EQ(std::string(rig.sys.snapshot().wifi_gate), "setup_ap_ok");
  rig.sys.poll_runtime(40000, true, false);
  CHECK(rig.sys.is_boot_marked_stable());
  CHECK_EQ(std::string(rig.sys.get_seal_reason()), "setup_ap_ok");
  CHECK_EQ(rig.sealed.size(), 1u);
  CHECK_EQ(std::string(rig.sealed[0].wifi_gate), "setup_ap_ok");
}

TEST_CASE(test_lifecycle_connected_probation_is_unchanged) {
  TrialRig rig;
  rig.sys.poll_runtime(29999, true, true);
  CHECK_FALSE(rig.sys.is_boot_marked_stable());
  rig.sys.poll_runtime(30000, true, true);
  CHECK(rig.sys.is_boot_marked_stable());
  CHECK_EQ(std::string(rig.sys.get_seal_reason()), "probation_passed");
  CHECK_EQ(std::string(rig.sealed[0].reason), "probation_passed");
}

// ------------------------------------------------------------------------------
// Scorecard throttle: no repeated banners while the verdict does not change
// ------------------------------------------------------------------------------

TEST_CASE(test_scorecard_throttle_prints_on_change_and_final_only) {
  ScorecardThrottle t;
  const auto waiting = QualificationFailureReason::WIFI_COMPONENT_FAILED;
  const auto none_gate = WifiGateVerdict::NO_EVIDENCE;
  CHECK(t.next(waiting, none_gate, 30000) == ScorecardAction::FULL);  // first card
  unsigned full = 0, line = 0;
  for (uint32_t ms = 35000; ms < 150000; ms += 5000) {                // identical verdicts every 5 s
    const ScorecardAction a = t.next(waiting, none_gate, ms);
    full += a == ScorecardAction::FULL;
    line += a == ScorecardAction::STATUS_LINE;
  }
  CHECK_EQ(full, 0u);
  CHECK_EQ(line, 1u);  // 90 s -> one line (at 90 s), the next would be at 150 s
  // A changed Wi-Fi gate verdict prints the full card again
  CHECK(t.next(waiting, WifiGateVerdict::ROUTER_ABSENT, 150000) == ScorecardAction::FULL);
  CHECK(t.next(waiting, WifiGateVerdict::ROUTER_ABSENT, 155000) == ScorecardAction::NONE);
  // A changed failure reason prints too
  CHECK(t.next(QualificationFailureReason::OTA_COMPONENT_FAILED, WifiGateVerdict::ROUTER_ABSENT, 160000) ==
        ScorecardAction::FULL);
  // The final commit / condemn always prints, repeated or not
  CHECK(t.next(QualificationFailureReason::NONE, WifiGateVerdict::ROUTER_ABSENT, 165000) == ScorecardAction::FULL);
  CHECK(t.next(QualificationFailureReason::NONE, WifiGateVerdict::ROUTER_ABSENT, 170000) == ScorecardAction::FULL);
  CHECK(t.next(QualificationFailureReason::WIFI_CANNOT_ASSOCIATE, none_gate, 175000) == ScorecardAction::FULL);
  t.reset();
  CHECK(t.next(waiting, none_gate, 30000) == ScorecardAction::FULL);
}

// ------------------------------------------------------------------------------
// OTA started during the trial: the running image is sealed first
// ------------------------------------------------------------------------------

TEST_CASE(test_ota_start_during_trial_seals_the_running_image_first) {
  TrialRig rig;
  CHECK(OtaSlotManager::is_running_image_on_trial());
  CHECK(rig.sys.seal_trial_for_ota(12000));
  CHECK(rig.sys.is_boot_marked_stable());
  CHECK_EQ(rig.sys.get_state(), LifecycleState::COMMITTED_STABLE);
  CHECK_EQ(std::string(rig.sys.get_seal_reason()), "ota_started");
  CHECK_FALSE(OtaSlotManager::is_trial_active());
  CHECK_FALSE(OtaSlotManager::is_running_image_on_trial());
  CHECK_EQ(rig.sealed.size(), 1u);  // the callback runs the event, LED and recipe commit hook
  CHECK_EQ(std::string(rig.sealed[0].reason), "ota_started");
  CHECK_EQ(rig.sealed[0].uptime_ms, 12000u);
  // sealed once: a second OTA start (or a probation pass) does nothing more
  CHECK_FALSE(rig.sys.seal_trial_for_ota(13000));
  rig.sys.poll_runtime(40000, true, true);
  CHECK_EQ(rig.sealed.size(), 1u);
}

TEST_CASE(test_ota_start_on_a_committed_image_seals_nothing) {
  test::reset_test_rtc();
  SystemLifecycle sys;
  sys.init(0x1000u);
  int callbacks = 0;
  sys.set_stability_callback([&](const StabilityQualifiedEvent &) { callbacks++; });
  CHECK_FALSE(sys.is_ota_trial());
  CHECK_FALSE(sys.seal_trial_for_ota(5000));
  CHECK_EQ(callbacks, 0);
  test::reset_test_rtc();
}

TEST_CASE(test_stability_sealed_event_carries_reason_and_wifi_gate) {
  EventDispatcher dispatcher;
  std::vector<std::map<std::string, std::string>> events;
  dispatcher.set_event_sink([&](const std::string &, const std::map<std::string, std::string> &data) {
    events.push_back(data);
  });
  StabilityQualifiedEvent evt{42000, "ota_1"};
  evt.reason = "ota_started";
  evt.wifi_gate = "no_evidence";
  dispatcher.dispatch_stability_sealed(evt);
  dispatcher.on_client_connected();
  CHECK_EQ(events.size(), 1u);
  CHECK_EQ(events[0].at("event"), "flash_stability_sealed");
  CHECK_EQ(events[0].at("reason"), "ota_started");
  CHECK_EQ(events[0].at("wifi_gate"), "no_evidence");
  CHECK_EQ(events[0].at("uptime_s"), "42");

  // Default payload (plain probation without gate evidence): reason defaults, wifi_gate is omitted
  events.clear();
  dispatcher.dispatch_stability_sealed(StabilityQualifiedEvent{30000, "ota_0"});
  dispatcher.on_client_connected();
  CHECK_EQ(events.size(), 1u);
  CHECK_EQ(events[0].at("reason"), "probation_passed");
  CHECK_EQ(events[0].count("wifi_gate"), 0u);
}

// ------------------------------------------------------------------------------
// Slot swap refused during a trial
// ------------------------------------------------------------------------------

TEST_CASE(test_slot_swap_refusal_table) {
  CHECK(slot_swap_refusal_reason(false, true) == nullptr);
  CHECK_EQ(std::string(slot_swap_refusal_reason(true, true)), "trial_active");
  CHECK_EQ(std::string(slot_swap_refusal_reason(true, false)), "trial_active");  // the trial wins
  CHECK_EQ(std::string(slot_swap_refusal_reason(false, false)), "inactive_slot_invalid");
}

TEST_CASE(test_slot_swap_refused_event_is_emitted_immediately) {
  EventDispatcher dispatcher;
  std::vector<std::map<std::string, std::string>> events;
  dispatcher.set_event_sink([&](const std::string &, const std::map<std::string, std::string> &data) {
    events.push_back(data);
  });
  SlotSwapRefusedEvent evt;
  evt.reason = "trial_active";
  dispatcher.dispatch_slot_swap_refused(evt);
  CHECK_EQ(events.size(), 1u);
  CHECK_EQ(events[0].at("event"), "slot_swap_refused");
  CHECK_EQ(events[0].at("reason"), "trial_active");
}

TEST_CASE(test_swap_is_refused_while_the_running_image_is_on_trial) {
  TrialRig rig;
  OtaSlotManager ota;
  CHECK(OtaSlotManager::is_running_image_on_trial());
  CHECK_EQ(std::string(ota.swap_refusal_reason()), "trial_active");
  CHECK_FALSE(ota.execute_safe_slot_swap());  // host build: false either way, the device build prints the reason
  rig.sys.seal_trial_for_ota(1000);
  CHECK_FALSE(OtaSlotManager::is_running_image_on_trial());
}

static SlotInspectionResult fake_bootable_other_slot() {
  SlotInspectionResult r;
  r.inactive_slot = "ota_1";
  r.is_valid = true;
  r.is_safe_to_boot = true;
  r.found_brand = "mitsubishi";
  r.desc_version = "0.1.0-alpha.6";
  return r;
}

// Board finding 2026-11-28 (E1): a half-written other slot passes the headers-only inspection but fails the full image check
// inside esp_ota_set_boot_partition(). Afterwards the slot must read `invalid` and must not be offered again.
TEST_CASE(test_failed_full_verify_marks_the_other_slot_invalid) {
  TrialRig rig;
  rig.sys.seal_trial_for_ota(1000);  // not on trial, so only the other slot decides
  OtaSlotManager ota;
  ota.set_slot_inspector(&fake_bootable_other_slot);

  CHECK(ota.swap_refusal_reason() == nullptr);
  CHECK(ota.get_other_slot_info().status == OtherSlotStatus::BOOTABLE);
  CHECK(ota.swap_failure_reason() == nullptr);

  ota.mark_other_slot_unverifiable();  // what execute_safe_slot_swap() does when esp_ota_set_boot_partition() fails

  CHECK(ota.get_other_slot_info().status == OtherSlotStatus::INVALID);
  CHECK_EQ(std::string(ota.get_other_slot_info().image.version), "0.1.0-alpha.6");  // still named
  CHECK_FALSE(ota.is_swap_ready());
  CHECK_EQ(std::string(ota.swap_refusal_reason()), "inactive_slot_invalid");
}

// The refusal that follows a failed swap carries the new reason (it fits the 24-byte FixedText).
TEST_CASE(test_slot_swap_refused_carries_image_verify_failed) {
  EventDispatcher dispatcher;
  std::vector<std::map<std::string, std::string>> events;
  dispatcher.set_event_sink([&](const std::string &, const std::map<std::string, std::string> &data) {
    events.push_back(data);
  });
  SlotSwapRefusedEvent evt;
  evt.reason = "image_verify_failed";
  dispatcher.dispatch_slot_swap_refused(evt);
  CHECK_EQ(events.size(), 1u);
  CHECK_EQ(events[0].at("reason"), "image_verify_failed");
}

// ------------------------------------------------------------------------------
// The ota_rollback event survives a reboot until it was delivered
// ------------------------------------------------------------------------------

TEST_CASE(test_ota_rollback_event_survives_a_reboot_until_delivered) {
  test::reset_test_rtc();
  WifiGateObserver::reset();

  // The trial image (token 0x2000) condemns itself: RTC alert + reason
  {
    OtaSlotManager::arm_trial_rollback(0x00010000u);
    SystemLifecycle trial;
    trial.init(0x2000u);
    BootQualificationMetrics starved = healthy(ota_constants::PROBATION_MS);
    starved.wifi_component_ready = true;
    starved.min_free_dram = 1000;
    CHECK(is_critical_qualification_failure(OtaSlotManager::process_trial_qualification(starved)));
  }

  auto wire = [](EventDispatcher &d, bool &connected, std::vector<std::map<std::string, std::string>> &events) {
    d.set_connection_predicate([&connected]() { return connected; });
    d.set_event_sink([&events](const std::string &, const std::map<std::string, std::string> &data) {
      events.push_back(data);
    });
    d.set_rollback_ack_callback([]() { OtaSlotManager::acknowledge_rollback_alert(); });
  };

  // Boot A (old image): Home Assistant is not connected yet; the event is latched, the RTC alert must stay
  {
    SystemLifecycle boot_a;
    boot_a.init(0x1000u);
    CHECK(boot_a.is_ota_rolled_back());
    EventDispatcher d;
    bool connected = false;
    std::vector<std::map<std::string, std::string>> events;
    wire(d, connected, events);
    d.dispatch_rollback(boot_a.get_rollback_event("ota_0"));
    CHECK(d.has_pending_rollback());
    CHECK(events.empty());
    CHECK(OtaSlotManager::is_rollback_pending());  // detecting the rollback did not clear the alert
  }

  // Reboot before Home Assistant connected (RTC RAM survives a soft reset): the alert is still there
  {
    SystemLifecycle boot_b;
    boot_b.init(0x1000u, /*image_is_new=*/false);
    CHECK(boot_b.is_ota_rolled_back());
    CHECK_EQ(boot_b.get_rollback_reason(), "dram_starvation");
    EventDispatcher d;
    bool connected = false;
    std::vector<std::map<std::string, std::string>> events;
    wire(d, connected, events);
    d.dispatch_rollback(boot_b.get_rollback_event("ota_0"));
    CHECK(OtaSlotManager::is_rollback_pending());

    // Home Assistant connects: delivered, and only now the alert is cleared
    connected = true;
    d.on_client_connected();
    CHECK_EQ(events.size(), 1u);
    CHECK_EQ(events[0].at("event"), "ota_rollback");
    CHECK_EQ(events[0].at("reason"), "dram_starvation");
    CHECK_FALSE(OtaSlotManager::is_rollback_pending());
    OtaSlotManager::acknowledge_rollback_report();  // device_boot (kind=rollback) was delivered first
    boot_b.poll_runtime(35000, true, true);  // a healthy session clears the unstable-reboot counter
  }

  // Next boot: nothing left to report
  {
    SystemLifecycle boot_c;
    boot_c.init(0x1000u, /*image_is_new=*/false);
    CHECK_FALSE(boot_c.is_ota_rolled_back());
    CHECK_EQ(boot_c.get_state(), LifecycleState::COMMITTED_STABLE);
  }
  test::reset_test_rtc();
}
