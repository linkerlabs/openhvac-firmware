// WP-ID-1b: event contract v2. KvPayload / FieldSink / field groups, device_boot (every connect, first, checked delivery),
// the firmware-history stamp written only after delivery (at-least-once), rollback counted once, bus_status_changed,
// recipe_changed, verbose_debug_changed, trial_extended, power_fault_cleared baseline, the SWAP / COMMIT token fixes.
#include "framework/test_framework.h"
#include "test_helpers.h"
#include "key_recorder.h"
#include "mock_json.h"
#include "esphome/core/hal.h"
#include "modules/events/event_dispatcher.h"
#include "modules/events/kv_payload.h"
#include "modules/events/openhvac_events.h"
#include "modules/hardware/board_descriptor.h"
#include "modules/hvac/bus_monitor.h"
#include "modules/lifecycle/boot_qualifier.h"
#include "modules/lifecycle/firmware_history.h"
#include "modules/lifecycle/ota_slot_manager.h"
#include "modules/lifecycle/system_lifecycle.h"
#include "modules/lifecycle/wifi_gate.h"
#include "modules/telemetry/device_boot.h"
#include "modules/telemetry/field_groups.h"
#include "modules/telemetry/telemetry_dispatcher.h"
#include "modules/utils/bounded_json_writer.h"
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace esphome::openhvac_core;

namespace {

using Event = std::map<std::string, std::string>;

FirmwareIdentity ident(const char *brand, const char *version, const char *commit, const char *sha) {
  return make_firmware_identity(brand, version, commit, 1795900000u, sha);
}

// ---- KvPayload ----------------------------------------------------------------------------------------------------

std::set<std::string> keys_of(const EventPayload &p) {
  std::set<std::string> out;
  for (size_t i = 0; i < p.size(); i++) {
    out.insert(p.key_at(i));
  }
  return out;
}

// A writer must put the same keys, in the same order, whatever the sink: telemetry (BoundedJsonWriter), events (KvPayload).
template <typename F>
void check_sinks_agree(F writer) {
  KeyRecorder recorder;
  writer(recorder);
  EventPayload payload;
  writer(payload);
  MockJsonObject root;
  auto json = make_bounded_writer<640>(root, "test");
  writer(json);
  CHECK_FALSE(recorder.keys.empty());
  CHECK_EQ(payload.size(), recorder.keys.size());
  CHECK_EQ(root.size(), recorder.keys.size());
  CHECK_FALSE(payload.overflow());
  for (size_t i = 0; i < recorder.keys.size() && i < payload.size(); i++) {
    CHECK_EQ(std::string(payload.key_at(i)), recorder.keys[i]);
    CHECK(root.has(recorder.keys[i]));
  }
}

PlatformSnapshot full_snapshot() {
  static const std::string kBlockHex(192, 'a');  // the 96-byte factory block as hex (WP-ID-1c)
  PlatformSnapshot s;
  s.identity.board_name = "openhvac";
  s.identity.board_rev = "1.0";
  s.identity.profile = find_board_profile(1, 0);
  s.identity.source = 2;
  s.identity.key_id = 0;
  s.identity.id_block = kBlockHex.c_str();
  s.bus.recipe_id = "AS-12UW4RYDTV02";
  s.bus.recipe_src = "nvs";
  s.bus.recipe_ovr = 24;
  s.bus.uart_cfg = 3;
  s.bus.baud = 9600;
  s.bus.hvac_online = true;
  s.lifecycle.reset_reason = "Software Crash (Panic)";  // the longest brief reset text
  s.lifecycle.boot_count = 4294967295u;
  s.lifecycle.ota_trial = true;
  s.lifecycle.boot_stable = false;
  s.lifecycle.trial_remaining_s = 17;
  s.lifecycle.seal_reason = "credentials_changed";
  s.lifecycle.wifi_gate = "wifi_cannot_associate";
  s.verbose_debug = true;
  s.history.last_change.kind = FirmwareChangeKind::BRAND_SWITCH;
  s.history.last_change.has_from = true;
  s.history.last_change.from = ident("mitsubishi-elec", "0.123.456-alpha.789", "0123456789abcd-dirty", "0123456789abcdef");
  s.history.other_slot.status = OtherSlotStatus::BOOTABLE;
  copy_text(s.history.other_slot.slot, sizeof(s.history.other_slot.slot), "ota_1");
  s.history.other_slot.has_image = true;
  s.history.other_slot.official = true;
  s.history.other_slot.image = ident("mitsubishi-elec", "0.123.456-alpha.789", "0123456789abcd-dirty", "0123456789abcdef");
  return s;
}

SystemVerdict full_verdict() {
  SystemVerdict v;
  v.flash_status = "verifying";
  v.running_slot = "ota_0";
  v.app_version = "0.123.456-alpha.789";
  snprintf(v.commit, sizeof(v.commit), "0123456789abcd-");
  v.bus_status = "protocol_mismatch";
  return v;
}

EventPayload device_boot_payload(const PlatformSnapshot &snap, const SystemVerdict &v) {
  EventPayload p;
  p.put(event_keys::MAC, "88:F1:55:93:63:A8");
  p.put(event_keys::EVENT, "device_boot");
  write_device_boot(snap, v, "9f3a1c07b2e4d658", p);
  return p;
}

// ---- boot simulation (exactly the order OpenHVACCore uses) -----------------------------------------------------------

class MemStamp : public FirmwareHistoryStore {
 public:
  bool has{false};
  uint64_t stamp{0};
  int writes{0};
  bool read(uint64_t &out) override {
    if (!has) return false;
    out = stamp;
    return true;
  }
  bool write(uint64_t in) override {
    stamp = in;
    has = true;
    writes++;
    return true;
  }
};

struct BootResult {
  FirmwareChange change;
  bool unreported{false};
  std::string reason;
  uint32_t rollback_count{0};
};

struct Device {
  MemStamp store;
  FirmwareHistory history;
  Device() {
    test::reset_test_rtc();
    history.set_store(&store);
  }
  ~Device() { test::reset_test_rtc(); }

  // One boot: load the stamp, lifecycle init (rollback detection), classify. `deliver`: device_boot reached Home Assistant,
  // which stamps the history and clears the hand-over notes (OpenHVACCore::on_device_boot_delivered).
  BootResult boot(uint32_t token, const FirmwareIdentity &running, const FirmwareIdentity *other, bool deliver) {
    uint64_t stamp = 0;
    const bool has = history.load_last_stamp(stamp);
    const uint64_t *stored = has ? &stamp : nullptr;
    const bool is_new = is_new_image_since_last_boot(stored, running);
    SystemLifecycle lifecycle;
    lifecycle.init(token, is_new);
    const bool revert = OtaSlotManager::manual_revert_pending();
    BootResult r;
    r.change = classify_firmware_change(stored, running, other, lifecycle.is_rollback_unreported(), revert);
    r.unreported = lifecycle.is_rollback_unreported();
    r.reason = lifecycle.get_rollback_reason();
    r.rollback_count = OtaSlotManager::get_rollback_count();
    if (deliver) {
      deliver_now(running);
    }
    return r;
  }

  void deliver_now(const FirmwareIdentity &running) {
    uint64_t stamp = 0;
    const bool has = history.load_last_stamp(stamp);
    history.remember_running(running, has ? &stamp : nullptr);
    OtaSlotManager::clear_manual_revert();
    OtaSlotManager::acknowledge_rollback_report();
  }
};

void starve_trial_image() {
  BootQualificationMetrics starved{};  // the trial image fails a critical gate and condemns itself
  starved.uptime_ms = ota_constants::PROBATION_MS;
  starved.ota_component_ready = true;
  starved.wifi_component_ready = true;
  starved.max_loop_delta_ms = 10;
  starved.min_free_dram = 1000;
  starved.largest_free_block = ota_constants::MIN_LARGEST_BLOCK + 1000;
  starved.stack_headroom_bytes = ota_constants::MIN_STACK_HEADROOM + 500;
  CHECK(is_critical_qualification_failure(OtaSlotManager::process_trial_qualification(starved)));
}

struct TrialRig {
  SystemLifecycle sys;
  std::vector<StabilityQualifiedEvent> sealed;
  std::vector<TrialExtendedEvent> extended;
  TrialRig() {
    test::reset_test_rtc();
    WifiGateObserver::reset();
    OtaSlotManager::arm_trial_rollback(0x00010000u);
    sys.init(0x2000u);
    sys.set_stability_callback([this](const StabilityQualifiedEvent &e) { this->sealed.push_back(e); });
    sys.set_trial_extended_callback([this](const TrialExtendedEvent &e) { this->extended.push_back(e); });
  }
  ~TrialRig() {
    test::reset_test_rtc();
    WifiGateObserver::reset();
  }
};

class MemRecipeStore : public HvacRecipeStore {
 public:
  bool has{false};
  HvacRecipeRecord rec{};
  bool fail_writes{false};
  bool read(HvacRecipeRecord &r, size_t &len) override {
    if (!has) return false;
    r = rec;
    len = sizeof(rec);
    return true;
  }
  bool write(const HvacRecipeRecord &r) override {
    if (fail_writes) return false;
    rec = r;
    has = true;
    return true;
  }
  bool erase() override {
    has = false;
    return true;
  }
};

}  // namespace

// ==================================================================================================================
// KvPayload
// ==================================================================================================================

TEST_CASE(kv_payload_puts_every_value_type_as_text) {
  EventPayload p;
  p.put("s", "text");
  p.put("b1", true);
  p.put("b0", false);
  p.put("u8", static_cast<uint8_t>(200));
  p.put("u16", static_cast<uint16_t>(65535));
  p.put("u32", 4294967295u);
  p.put("i32", static_cast<int32_t>(-320));
  p.put("i8", static_cast<int8_t>(-127));
  CHECK_EQ(p.size(), 8u);
  CHECK_EQ(std::string(p.find("s")), "text");
  CHECK_EQ(std::string(p.find("b1")), "true");
  CHECK_EQ(std::string(p.find("b0")), "false");
  CHECK_EQ(std::string(p.find("u8")), "200");
  CHECK_EQ(std::string(p.find("u16")), "65535");
  CHECK_EQ(std::string(p.find("u32")), "4294967295");
  CHECK_EQ(std::string(p.find("i32")), "-320");
  CHECK_EQ(std::string(p.find("i8")), "-127");
  CHECK(p.find("absent") == nullptr);
  CHECK_FALSE(p.overflow());
  p.clear();
  CHECK_EQ(p.size(), 0u);
}

TEST_CASE(kv_payload_overflow_sets_the_flag_and_drops_the_entry) {
  EventPayload p;
  for (size_t i = 0; i < EventPayload::CAPACITY; i++) {
    p.put("k", static_cast<uint32_t>(i));
  }
  CHECK_EQ(p.size(), EventPayload::CAPACITY);
  CHECK_FALSE(p.overflow());
  p.put("one_too_many", 1u);  // entry 49
  CHECK(p.overflow());
  CHECK_EQ(p.size(), EventPayload::CAPACITY);
  p.clear();
  CHECK_FALSE(p.overflow());  // cleared with the payload

  p.put("long", std::string(60, 'x').c_str());  // longer than 39 characters
  CHECK(p.overflow());
  CHECK_EQ(strlen(p.find("long")), 39u);  // truncated, never overrun
  p.clear();
  p.put("exact", std::string(39, 'y').c_str());
  CHECK_FALSE(p.overflow());
  CHECK_EQ(strlen(p.find("exact")), 39u);
}

TEST_CASE(kv_payload_put_ref_keeps_a_192_character_value_intact) {
  const std::string block(192, 'a');
  EventPayload p;
  p.put_ref("id_block", block.c_str());
  CHECK_FALSE(p.overflow());
  CHECK_EQ(strlen(p.value_at(0)), 192u);
  CHECK(p.value_at(0) == block.c_str());  // by pointer, no copy
}

TEST_CASE(event_payload_capacity_is_48_and_fits_the_1b_device_boot_with_room_for_the_1c_identity_keys) {
  CHECK_EQ(EventPayload::CAPACITY, 48u);
  const EventPayload full = device_boot_payload(full_snapshot(), full_verdict());
  // mac, event, boot_id, 2 capabilities, 6 running image, kind + 4 from, 5 identity names, 3 authenticity (id_source, key_id,
  // id_block), 5 recipe, 2 boot facts, verbose_debug, setup_state (WP-SETUP-1), 2 bus, 8 other slot (2 + 6),
  // 5 OTA state (2 + 3) = 48: the payload is now FULL. The next device_boot key must raise EventPayload's capacity
  CHECK_EQ(full.size(), 48u);
  CHECK_EQ(full.size(), EventPayload::CAPACITY);
  CHECK_FALSE(full.overflow());
  CHECK(full.size() <= EventPayload::CAPACITY);
}

// ==================================================================================================================
// Field groups: one writer, every sink
// ==================================================================================================================

TEST_CASE(field_groups_put_the_same_keys_through_every_sink) {
  check_sinks_agree([](auto &w) { write_recipe_state({"r1", "nvs", 24, 3, 9600}, w); });
  check_sinks_agree([](auto &w) { write_capabilities({1, 2}, w); });
  check_sinks_agree([](auto &w) { write_boot_facts({"Power On", 14}, w); });
  check_sinks_agree([](auto &w) { write_running_image({"mitsubishi", "0.1.0", "abc1234", "ota_0", true, 1795900000u}, w); });
  check_sinks_agree([](auto &w) { write_bus_verdict("synced", true, w); });
  FirmwareChange none;
  check_sinks_agree([&](auto &w) { write_firmware_change(none, w); });
  FirmwareChange update;
  update.kind = FirmwareChangeKind::UPDATE;
  update.has_from = true;
  update.from = ident("mitsubishi", "0.1.0", "abc1234", "0123456789abcdef");
  check_sinks_agree([&](auto &w) { write_firmware_change(update, w); });
  OtherSlotInfo empty;
  empty.status = OtherSlotStatus::EMPTY;
  check_sinks_agree([&](auto &w) { write_other_slot(empty, w); });
  check_sinks_agree([&](auto &w) { write_other_slot(full_snapshot().history.other_slot, w); });
  check_sinks_agree([](auto &w) { write_ota_state({"verified", false, 0, "", ""}, w); });
  check_sinks_agree([](auto &w) { write_ota_state({"verifying", true, 17, "probation_passed", "connected"}, w); });
}

TEST_CASE(field_group_optional_keys_follow_their_conditions) {
  KeyRecorder r;
  write_firmware_change(FirmwareChange{}, r);
  CHECK_EQ(r.keys.size(), 1u);  // `kind` is always present; no from_* for none
  KeyRecorder o;
  write_ota_state({"verified", false, 0, "", ""}, o);
  CHECK_EQ(o.keys.size(), 2u);  // flash_status, trial_active only
  KeyRecorder t;
  write_ota_state({"verifying", true, 17, "", "no_evidence"}, t);
  CHECK_EQ(t.keys.size(), 4u);  // + trial_remaining_s, wifi_gate
}

TEST_CASE(telemetry_slices_use_the_shared_groups_and_keep_their_keys) {
  PlatformSnapshot snap = full_snapshot();
  const SystemVerdict v = full_verdict();
  MockJsonObject live;
  auto lw = make_bounded_writer<640>(live, "live");
  LiveTelemetrySlice::capture(snap, v).serialize(lw);
  CHECK_EQ(live.get("recipe"), "AS-12UW4RYDTV02");
  CHECK_EQ(live.get("recipe_src"), "nvs");
  CHECK_EQ(live.get("recipe_ovr"), "24");
  CHECK_EQ(live.get("uart_cfg"), "3");
  CHECK_EQ(live.get("baud"), "9600");
  CHECK_EQ(live.get("bus_status"), "protocol_mismatch");
  CHECK_EQ(live.get("hvac_online"), "true");

  MockJsonObject stat;
  auto sw = make_bounded_writer<640>(stat, "static");
  StaticTelemetrySlice::capture(snap, v).serialize(sw);
  CHECK_EQ(stat.get("contract_version"), "3");
  CHECK_EQ(stat.get("recipe_caps"), "1");
  CHECK_EQ(stat.get("reset_reason"), "Software Crash (Panic)");
  CHECK(stat.has("boot_count"));
  CHECK_FALSE(stat.has("verbose_debug"));

  MockJsonObject sys;
  auto yw = make_bounded_writer<512>(sys, "system");
  SystemTelemetrySlice::capture(snap).serialize(yw);
  CHECK_EQ(sys.get("verbose_debug"), "true");  // WP-ID-1 decision 4: also in `system`
  snap.verbose_debug = false;
  MockJsonObject sys2;
  auto yw2 = make_bounded_writer<512>(sys2, "system");
  SystemTelemetrySlice::capture(snap).serialize(yw2);
  CHECK_EQ(sys2.get("verbose_debug"), "false");

  MockJsonObject hist;
  auto hw = make_bounded_writer<512>(hist, "history");
  HistoryTelemetrySlice::capture(snap).serialize(hw);
  CHECK_EQ(hist.get("prev_slot"), "ota_1");
  CHECK_EQ(hist.get("prev_status"), "bootable");
  CHECK_EQ(hist.get("prev_official"), "true");
  CHECK_EQ(hist.get("last_change"), "brand_switch");
}

// ==================================================================================================================
// device_boot payload
// ==================================================================================================================

TEST_CASE(device_boot_payload_full_and_minimal_key_sets) {
  const EventPayload full = device_boot_payload(full_snapshot(), full_verdict());
  const std::set<std::string> fk = keys_of(full);
  for (const char *k : {"mac", "event", "boot_id", "contract_version", "recipe_caps", "brand", "firmware_version", "commit",
                        "slot", "official_build", "build_time", "kind", "from_brand", "from_version", "from_commit",
                        "from_sha", "recipe", "recipe_src", "recipe_ovr", "uart_cfg", "baud", "reset_reason", "boot_count",
                        "verbose_debug", "bus_status", "hvac_online", "prev_slot", "prev_status", "prev_brand",
                        "prev_version", "prev_commit", "prev_sha", "prev_built", "prev_official", "flash_status",
                        "trial_active", "trial_remaining_s", "seal_reason", "wifi_gate"}) {
    CHECK(fk.count(k) == 1u);
  }
  CHECK_EQ(std::string(full.find("event")), "device_boot");
  CHECK_EQ(std::string(full.find("boot_id")), "9f3a1c07b2e4d658");
  CHECK_EQ(std::string(full.find("contract_version")), "3");
  CHECK_EQ(std::string(full.find("kind")), "brand_switch");
  CHECK_EQ(std::string(full.find("slot")), "ota_0");
  CHECK_EQ(std::string(full.find("trial_active")), "true");
  CHECK_EQ(std::string(full.find("trial_remaining_s")), "17");
  CHECK_EQ(std::string(full.find("verbose_debug")), "true");
  CHECK_EQ(std::string(full.find("bus_status")), "protocol_mismatch");
  // the longest values fit the 39-character slot: no overflow
  CHECK_FALSE(full.overflow());

  // Minimal: nothing changed, other slot empty, not on trial, verified, nothing sealed
  PlatformSnapshot snap;
  snap.history.other_slot.status = OtherSlotStatus::EMPTY;
  copy_text(snap.history.other_slot.slot, sizeof(snap.history.other_slot.slot), "ota_1");
  SystemVerdict v;
  const EventPayload minimal = device_boot_payload(snap, v);
  CHECK_EQ(minimal.size(), 34u);  // 26 + the 7 identity keys (no id_block without a factory block) + setup_state
  CHECK_EQ(std::string(minimal.find("kind")), "none");  // `kind` is always present
  for (const char *k : {"from_brand", "from_version", "from_commit", "from_sha", "prev_brand", "prev_version", "prev_commit",
                        "prev_sha", "prev_built", "prev_official", "trial_remaining_s", "seal_reason", "wifi_gate"}) {
    CHECK(minimal.find(k) == nullptr);
  }
  CHECK_EQ(std::string(minimal.find("prev_status")), "empty");  // never `pending` after setup()
  CHECK_EQ(std::string(minimal.find("trial_active")), "false");
  CHECK_EQ(std::string(minimal.find("flash_status")), "verified");
}

TEST_CASE(device_boot_kind_none_has_no_from_keys_and_update_has_all_four) {
  PlatformSnapshot snap = full_snapshot();
  snap.history.last_change = FirmwareChange{};
  const EventPayload none = device_boot_payload(snap, full_verdict());
  CHECK_EQ(std::string(none.find("kind")), "none");
  CHECK(none.find("from_brand") == nullptr);
  snap.history.last_change.kind = FirmwareChangeKind::UPDATE;
  snap.history.last_change.has_from = true;
  snap.history.last_change.from = ident("mitsubishi", "0.1.0", "abc1234", "0123456789abcdef");
  const EventPayload update = device_boot_payload(snap, full_verdict());
  CHECK_EQ(std::string(update.find("kind")), "update");
  CHECK_EQ(std::string(update.find("from_brand")), "mitsubishi");
  CHECK_EQ(std::string(update.find("from_version")), "0.1.0");
  CHECK_EQ(std::string(update.find("from_commit")), "abc1234");
  CHECK_EQ(std::string(update.find("from_sha")), "0123456789abcdef");
}

TEST_CASE(boot_id_is_16_hex_chars_fixed_per_boot_and_new_after_a_reset) {
  char id[BOOT_ID_LEN];
  format_boot_id(id, 0x9f3a1c07u, 0xb2e4d658u);
  CHECK_EQ(std::string(id), "9f3a1c07b2e4d658");
  format_boot_id(id, 0x1u, 0x2u);
  CHECK_EQ(std::string(id), "0000000100000002");  // always 16 characters

  BootId boot;
  CHECK_FALSE(boot.valid());
  boot.ensure(0xAAAAAAAAu, 0xBBBBBBBBu);
  CHECK(boot.valid());
  const std::string first = boot.c_str();
  CHECK_EQ(first.size(), 16u);
  boot.ensure(0x11111111u, 0x22222222u);  // a second connect of the same boot: the same id
  CHECK_EQ(std::string(boot.c_str()), first);
  BootId after_reset;  // RAM only: a reset builds a new object
  after_reset.ensure(0x11111111u, 0x22222222u);
  CHECK(std::string(after_reset.c_str()) != first);
}

// ==================================================================================================================
// device_boot delivery (EventDispatcher)
// ==================================================================================================================

TEST_CASE(device_boot_is_sent_first_on_every_connect_edge_and_is_acknowledged_each_time) {
  EventDispatcher d;
  bool connected = false;
  bool subscribed = true;
  int delivered_calls = 0;
  std::vector<Event> events;
  d.set_connection_predicate([&]() { return connected; });
  d.set_checked_event_sink([&](const std::string &name, const Event &data) {
    CHECK_EQ(name, std::string(HA_OPENHVAC_EVENT_NAME));
    if (!subscribed) {
      return false;
    }
    events.push_back(data);
    return true;
  });
  d.set_device_boot_provider([](EventPayload &p) { p.put("boot_id", "0123456789abcdef"); });
  d.set_device_boot_delivered_callback([&]() { delivered_calls++; });

  // offline: nothing, nothing armed
  d.loop(1000);
  CHECK_EQ(events.size(), 0u);
  CHECK_FALSE(d.has_pending_device_boot());

  // A rollback is already latched when HA connects: device_boot goes out BEFORE it
  d.dispatch_rollback({"ota_1", "0.0.9", "ota_0", "reset_during_trial", 1});
  connected = true;
  d.loop(2000);
  CHECK_EQ(events.size(), 2u);
  CHECK_EQ(events[0].at("event"), "device_boot");
  CHECK_EQ(events[0].at("boot_id"), "0123456789abcdef");
  CHECK(events[0].count("mac") == 1u);
  CHECK_EQ(events[1].at("event"), "ota_rollback");
  CHECK_EQ(delivered_calls, 1);
  CHECK_FALSE(d.has_pending_device_boot());

  // Connection stays: no repeat
  d.loop(3000);
  d.loop(9000);
  CHECK_EQ(events.size(), 2u);
  CHECK_EQ(delivered_calls, 1);

  // HA restarts: the connection drops (a loop tick sees it) and comes back: device_boot again, acknowledged again
  connected = false;
  d.loop(10000);
  connected = true;
  d.loop(11000);
  CHECK_EQ(events.size(), 3u);
  CHECK_EQ(events[2].at("event"), "device_boot");
  CHECK_EQ(events[2].at("boot_id"), "0123456789abcdef");  // same provider output: the same boot
  CHECK_EQ(delivered_calls, 2);
}

TEST_CASE(device_boot_is_retried_until_delivered_and_holds_back_the_latches) {
  EventDispatcher d;
  bool subscribed = false;
  int delivered_calls = 0;
  int rollback_acks = 0;
  std::vector<std::string> order;
  d.set_connection_predicate([]() { return true; });
  d.set_checked_event_sink([&](const std::string &, const Event &data) {
    if (!subscribed) {
      return false;  // the client connected but has not subscribed to HA actions yet
    }
    order.push_back(data.at("event"));
    return true;
  });
  d.set_device_boot_provider([](EventPayload &p) { p.put("boot_id", "0123456789abcdef"); });
  d.set_device_boot_delivered_callback([&]() { delivered_calls++; });
  d.set_rollback_ack_callback([&]() { rollback_acks++; });

  d.dispatch_rollback({"ota_1", "0.0.9", "ota_0", "reset_during_trial", 1});
  d.dispatch_trial_started({"ota_0", "0.1.0", 30, 1});
  d.loop(1000);
  d.loop(1700);
  CHECK_EQ(order.size(), 0u);
  CHECK(d.has_pending_device_boot());
  CHECK(d.has_pending_rollback());  // held back behind device_boot
  CHECK_EQ(delivered_calls, 0);
  CHECK_EQ(rollback_acks, 0);

  subscribed = true;
  d.loop(2300);
  const std::vector<std::string> expected = {"device_boot", "ota_rollback", "ota_trial_started"};
  CHECK_EQ(order.size(), expected.size());
  for (size_t i = 0; i < expected.size() && i < order.size(); i++) {
    CHECK_EQ(order[i], expected[i]);
  }
  CHECK_EQ(delivered_calls, 1);
  CHECK_EQ(rollback_acks, 1);
}

TEST_CASE(without_a_provider_nothing_is_armed_and_the_latches_flow_as_before) {
  EventDispatcher d;
  std::vector<std::string> order;
  d.set_event_sink([&](const std::string &, const Event &data) { order.push_back(data.at("event")); });
  d.dispatch_trial_started({"ota_1", "0.1.0", 30, 1});
  d.on_client_connected();
  CHECK_EQ(order.size(), 1u);
  CHECK_EQ(order[0], "ota_trial_started");
  CHECK_FALSE(d.has_pending_device_boot());
}

TEST_CASE(device_boot_is_not_repeated_while_the_same_connection_stays_up) {
  EventDispatcher d;
  int clients = 0;
  int boots = 0;
  d.set_connection_predicate([&]() { return clients > 0; });
  d.set_checked_event_sink([&](const std::string &, const Event &data) {
    if (data.at("event") == "device_boot") {
      boots++;
    }
    return true;
  });
  d.set_device_boot_provider([](EventPayload &) {});
  clients = 1;
  d.loop(1000);
  CHECK_EQ(boots, 1);
  d.loop(2000);
  d.loop(3000);
  CHECK_EQ(boots, 1);
}

// ==================================================================================================================
// trial_extended
// ==================================================================================================================

TEST_CASE(trial_extended_fires_once_per_trial_when_the_probation_passes_without_a_commit) {
  TrialRig rig;
  rig.sys.poll_runtime(29000, true, false);
  CHECK_EQ(rig.extended.size(), 0u);
  rig.sys.poll_runtime(35000, true, false);  // PROBATION_MS passed, Wi-Fi not connected: no commit
  CHECK_FALSE(rig.sys.is_boot_marked_stable());
  CHECK_EQ(rig.extended.size(), 1u);
  CHECK_EQ(std::string(rig.extended[0].reason), "wifi_waiting");
  CHECK_EQ(std::string(rig.extended[0].wifi_gate), "no_evidence");
  CHECK_EQ(rig.extended[0].ceiling_s, 300u);
  CHECK_EQ(std::string(rig.extended[0].slot), "ota_0");
  rig.sys.poll_runtime(41000, true, false);
  rig.sys.poll_runtime(120000, true, false);
  CHECK_EQ(rig.extended.size(), 1u);  // once per trial

  // Wi-Fi arrives: commit. Nothing more, and never a trial_extended after a commit.
  rig.sys.poll_runtime(130000, true, true);
  CHECK(rig.sys.is_boot_marked_stable());
  CHECK_EQ(rig.extended.size(), 1u);
  rig.sys.poll_runtime(140000, true, true);
  CHECK_EQ(rig.extended.size(), 1u);
}

TEST_CASE(trial_extended_never_fires_when_the_trial_commits_at_the_probation) {
  TrialRig rig;
  rig.sys.poll_runtime(30000, true, true);
  CHECK(rig.sys.is_boot_marked_stable());
  rig.sys.poll_runtime(35000, true, true);
  CHECK_EQ(rig.extended.size(), 0u);
}

TEST_CASE(trial_extended_is_latched_and_dropped_by_the_seal) {
  EventDispatcher d;
  std::vector<Event> events;
  d.set_event_sink([&](const std::string &, const Event &data) { events.push_back(data); });
  TrialExtendedEvent ext;
  ext.slot = "ota_1";
  ext.wifi_gate = "router_absent";
  d.dispatch_trial_extended(ext);
  CHECK(d.has_pending_trial_extended());
  d.on_client_connected();
  CHECK_EQ(events.size(), 1u);
  CHECK_EQ(events[0].at("event"), "trial_extended");
  CHECK_EQ(events[0].at("slot"), "ota_1");
  CHECK_EQ(events[0].at("reason"), "wifi_waiting");
  CHECK_EQ(events[0].at("wifi_gate"), "router_absent");
  CHECK_EQ(events[0].at("ceiling_s"), "300");
  CHECK_EQ(events[0].size(), 6u);

  // not delivered yet when the seal arrives: dropped, never sent after the commit
  d.dispatch_trial_extended(ext);
  d.dispatch_stability_sealed({35000, "ota_1"});
  CHECK_FALSE(d.has_pending_trial_extended());
  d.on_client_connected();
  CHECK_EQ(events.size(), 2u);
  CHECK_EQ(events[1].at("event"), "flash_stability_sealed");
}

// ==================================================================================================================
// Stamp after delivery (at-least-once change reporting) and the rollback count
// ==================================================================================================================

TEST_CASE(an_undelivered_update_is_reported_again_and_none_stays_none_after_delivery) {
  Device dev;
  const FirmwareIdentity r = ident("mitsubishi", "0.1.0", "aaaaaaa", "1111111111111111");
  const FirmwareIdentity n = ident("mitsubishi", "0.2.0", "bbbbbbb", "2222222222222222");

  CHECK(dev.boot(0x1111u, r, nullptr, true).change.kind == FirmwareChangeKind::FIRST_INSTALL);
  CHECK_EQ(dev.store.writes, 1);
  CHECK(dev.boot(0x1111u, r, nullptr, true).change.kind == FirmwareChangeKind::NONE);
  CHECK_EQ(dev.store.writes, 1);  // a normal reboot never touches flash

  // OTA to N: it commits (30 s) but Home Assistant never connects before the reset.
  OtaSlotManager::arm_trial_rollback(0x10000u);
  const BootResult first = dev.boot(0x2222u, n, &r, false);
  CHECK(first.change.kind == FirmwareChangeKind::UPDATE);
  OtaSlotManager::commit_stable_slot();
  CHECK_EQ(dev.store.writes, 1);  // nothing stamped at boot any more

  for (int i = 0; i < 3; i++) {  // every undelivered boot reports the SAME change again
    const BootResult again = dev.boot(0x2222u, n, &r, false);
    CHECK(again.change.kind == FirmwareChangeKind::UPDATE);
    CHECK_EQ(std::string(again.change.from.version), "0.1.0");
    CHECK_EQ(dev.store.writes, 1);
  }
  CHECK(dev.boot(0x2222u, n, &r, true).change.kind == FirmwareChangeKind::UPDATE);  // delivered
  CHECK_EQ(dev.store.writes, 2);                                                  // exactly one write per delivered change
  dev.deliver_now(n);  // a reconnect delivers device_boot again: no write
  dev.deliver_now(n);
  CHECK_EQ(dev.store.writes, 2);
  for (int i = 0; i < 3; i++) {
    CHECK(dev.boot(0x2222u, n, &r, true).change.kind == FirmwareChangeKind::NONE);  // none stays none
  }
  CHECK_EQ(dev.store.writes, 2);
}

TEST_CASE(an_undelivered_brand_switch_is_reported_again_as_a_brand_switch) {
  Device dev;
  const FirmwareIdentity mitsu = ident("mitsubishi", "0.1.0", "aaaaaaa", "1111111111111111");
  const FirmwareIdentity hisense = ident("hisense", "0.1.0", "bbbbbbb", "2222222222222222");
  dev.boot(0x1111u, mitsu, nullptr, true);
  OtaSlotManager::arm_trial_rollback(0x10000u);
  dev.boot(0x2222u, hisense, &mitsu, false);
  OtaSlotManager::commit_stable_slot();
  const BootResult again = dev.boot(0x2222u, hisense, &mitsu, false);
  CHECK(again.change.kind == FirmwareChangeKind::BRAND_SWITCH);
  CHECK_EQ(std::string(again.change.from.brand), "mitsubishi");
  CHECK(dev.boot(0x2222u, hisense, &mitsu, true).change.kind == FirmwareChangeKind::BRAND_SWITCH);
  CHECK(dev.boot(0x2222u, hisense, &mitsu, true).change.kind == FirmwareChangeKind::NONE);
}

TEST_CASE(an_undelivered_rollback_stays_a_rollback_is_counted_once_and_then_ends) {
  Device dev;
  const FirmwareIdentity good = ident("mitsubishi", "0.1.0", "aaaaaaa", "1111111111111111");
  const FirmwareIdentity bad = ident("mitsubishi", "0.2.0", "bbbbbbb", "2222222222222222");
  dev.boot(0x1111u, good, nullptr, true);

  // The trial image delivered its own device_boot (stamp = bad), then failed a critical gate at 30 s.
  OtaSlotManager::arm_trial_rollback(0x10000u);
  dev.boot(0x2222u, bad, &good, true);
  CHECK_EQ(dev.store.writes, 2);
  starve_trial_image();
  CHECK_EQ(OtaSlotManager::get_rollback_count(), 0u);  // the trial image does not count its own rollback

  // The bootloader runs the good image: rollback, counted once. Home Assistant is not reachable: undelivered.
  const BootResult rb1 = dev.boot(0x1111u, good, &bad, false);
  CHECK(rb1.change.kind == FirmwareChangeKind::ROLLBACK);
  CHECK_EQ(std::string(rb1.change.from.version), "0.2.0");
  CHECK(rb1.unreported);
  CHECK_EQ(rb1.rollback_count, 1u);
  CHECK_EQ(dev.store.writes, 2);

  // Resets before delivery: still a rollback (not update / downgrade / rebuild), still counted once.
  for (int i = 0; i < 3; i++) {
    const BootResult again = dev.boot(0x1111u, good, &bad, false);
    CHECK(again.change.kind == FirmwareChangeKind::ROLLBACK);
    CHECK_EQ(std::string(again.change.from.version), "0.2.0");
    CHECK_EQ(again.rollback_count, 1u);
  }

  // Delivered (device_boot first, then the ota_rollback alert is acknowledged).
  CHECK(dev.boot(0x1111u, good, &bad, true).change.kind == FirmwareChangeKind::ROLLBACK);
  OtaSlotManager::acknowledge_rollback_alert();
  CHECK_EQ(dev.store.writes, 3);

  for (int i = 0; i < 3; i++) {
    const BootResult later = dev.boot(0x1111u, good, &bad, true);
    CHECK(later.change.kind == FirmwareChangeKind::NONE);  // none stays none
    CHECK_FALSE(later.unreported);
    CHECK_EQ(later.rollback_count, 1u);
  }
  CHECK_EQ(dev.store.writes, 3);
}

TEST_CASE(a_bootloader_rollback_of_a_trial_that_never_delivered_is_still_reported_and_counted) {
  Device dev;
  const FirmwareIdentity good = ident("mitsubishi", "0.1.0", "aaaaaaa", "1111111111111111");
  const FirmwareIdentity bad = ident("mitsubishi", "0.2.0", "bbbbbbb", "2222222222222222");
  dev.boot(0x1111u, good, nullptr, true);

  // The trial image boots and panics before Home Assistant is reachable: no stamp, no RTC alert (reset_during_trial).
  OtaSlotManager::arm_trial_rollback(0x10000u);
  const BootResult trial = dev.boot(0x2222u, bad, &good, false);
  CHECK(trial.change.kind == FirmwareChangeKind::UPDATE);
  CHECK_EQ(dev.store.writes, 1);

  // The stored stamp still equals the good image, which used to hide the rollback. It is reported now.
  const BootResult rb = dev.boot(0x1111u, good, &bad, false);
  CHECK(rb.change.kind == FirmwareChangeKind::ROLLBACK);
  CHECK_EQ(std::string(rb.change.from.version), "0.2.0");
  CHECK_EQ(rb.reason, "reset_during_trial");
  CHECK_EQ(rb.rollback_count, 1u);
  CHECK(dev.boot(0x1111u, good, &bad, false).change.kind == FirmwareChangeKind::ROLLBACK);
  CHECK_EQ(OtaSlotManager::get_rollback_count(), 1u);
  CHECK(dev.boot(0x1111u, good, &bad, true).change.kind == FirmwareChangeKind::ROLLBACK);
  CHECK_EQ(dev.store.writes, 1);  // the stamp already equals the running image: delivery needs no write
  OtaSlotManager::acknowledge_rollback_alert();
  const BootResult later = dev.boot(0x1111u, good, &bad, true);
  CHECK(later.change.kind == FirmwareChangeKind::NONE);
  CHECK_EQ(later.rollback_count, 1u);
}

TEST_CASE(every_rollback_is_counted_once_each_including_a_second_one) {
  Device dev;
  const FirmwareIdentity good = ident("mitsubishi", "0.1.0", "aaaaaaa", "1111111111111111");
  const FirmwareIdentity bad = ident("mitsubishi", "0.2.0", "bbbbbbb", "2222222222222222");
  dev.boot(0x1111u, good, nullptr, true);
  for (uint32_t expected = 1; expected <= 3; expected++) {
    OtaSlotManager::arm_trial_rollback(0x10000u);
    dev.boot(0x2222u, bad, &good, false);  // trial boot, reset before anything
    const BootResult rb = dev.boot(0x1111u, good, &bad, false);
    CHECK(rb.change.kind == FirmwareChangeKind::ROLLBACK);
    CHECK_EQ(rb.rollback_count, expected);
    dev.boot(0x1111u, good, &bad, false);
    CHECK_EQ(OtaSlotManager::get_rollback_count(), expected);  // the second boot does not count again
    dev.deliver_now(good);
    OtaSlotManager::acknowledge_rollback_alert();
  }
  CHECK_EQ(OtaSlotManager::get_rollback_count(), 3u);
}

TEST_CASE(an_undelivered_revert_is_reported_again_and_the_note_is_bound_to_its_image) {
  Device dev;
  const FirmwareIdentity a = ident("mitsubishi", "0.1.0", "aaaaaaa", "1111111111111111");
  const FirmwareIdentity b = ident("mitsubishi", "0.2.0", "bbbbbbb", "2222222222222222");
  dev.boot(0x1111u, a, nullptr, true);
  OtaSlotManager::arm_trial_rollback(0x10000u);
  dev.boot(0x2222u, b, &a, true);
  OtaSlotManager::commit_stable_slot();

  OtaSlotManager::note_manual_revert();  // the user swaps back to A
  const BootResult revert = dev.boot(0x1111u, a, &b, false);
  CHECK(revert.change.kind == FirmwareChangeKind::REVERT);
  CHECK_EQ(std::string(revert.change.from.version), "0.2.0");
  CHECK(dev.boot(0x1111u, a, &b, false).change.kind == FirmwareChangeKind::REVERT);  // reset before delivery: again
  CHECK(dev.boot(0x1111u, a, &b, true).change.kind == FirmwareChangeKind::REVERT);   // delivered
  CHECK(dev.boot(0x1111u, a, &b, true).change.kind == FirmwareChangeKind::NONE);
  CHECK_FALSE(OtaSlotManager::manual_revert_pending());

  // An undelivered revert note must not turn a later OTA into a revert
  OtaSlotManager::note_manual_revert();
  dev.boot(0x2222u, b, &a, false);  // the user swapped to B, never delivered
  const BootResult p = dev.boot(0x3333u, ident("mitsubishi", "0.3.0", "ccccccc", "3333333333333333"), &b, false);
  CHECK(p.change.kind == FirmwareChangeKind::UPDATE);
}

// ==================================================================================================================
// Other events
// ==================================================================================================================

TEST_CASE(power_fault_cleared_is_sent_only_after_a_triggered_in_this_boot) {
  openhvac_test::set_millis(1000);
  EventDispatcher d;
  d.set_power_fault_cooldown(2000);
  std::vector<std::string> names;
  d.set_event_sink([&](const std::string &, const Event &data) { names.push_back(data.at("event")); });

  // The nominal baseline sample at boot is not news
  d.dispatch_power_fault({false, -20, 3300}, 1000);
  CHECK_EQ(names.size(), 0u);
  CHECK_FALSE(d.has_pending_power_fault());

  d.dispatch_power_fault({true, -400, 2900, "undervoltage"}, 4000);
  CHECK_EQ(names.size(), 1u);
  CHECK_EQ(names[0], "power_fault_triggered");
  d.dispatch_power_fault({false, -20, 3300}, 7000);
  CHECK_EQ(names.size(), 2u);
  CHECK_EQ(names[1], "power_fault_cleared");
}

TEST_CASE(a_fault_home_assistant_never_heard_of_does_not_send_a_cleared) {
  openhvac_test::set_millis(1000);
  EventDispatcher d;
  d.set_power_fault_cooldown(2000);
  bool subscribed = false;
  std::vector<std::string> names;
  d.set_checked_event_sink([&](const std::string &, const Event &data) {
    if (!subscribed) return false;
    names.push_back(data.at("event"));
    return true;
  });
  d.dispatch_power_fault({true, -400, 2900, "undervoltage"}, 1000);  // not delivered: nobody subscribed
  CHECK(d.has_pending_power_fault());
  d.dispatch_power_fault({false, -20, 3300}, 1500);  // recovered meanwhile: the newest state replaces it
  subscribed = true;
  d.loop(4000);
  CHECK_EQ(names.size(), 0u);  // HA never heard of the fault: no "cleared" either
  CHECK_FALSE(d.has_pending_power_fault());
}

TEST_CASE(recipe_changed_service_and_reset_are_immediate_with_the_effective_state) {
  EventDispatcher d;
  std::vector<Event> events;
  d.set_connection_predicate([]() { return true; });
  d.set_event_sink([&](const std::string &, const Event &data) { events.push_back(data); });

  RecipeChangedEvent svc;
  svc.source = "service";
  svc.brand = "mitsubishi";
  svc.recipe = "AS-12UW4RYDTV02";
  svc.recipe_src = "nvs";
  svc.recipe_ovr = 24;
  svc.uart_cfg = 3;
  svc.baud = 9600;
  svc.persisted = true;
  d.dispatch_recipe_changed(svc);
  CHECK_EQ(events.size(), 1u);
  CHECK_EQ(events[0].at("event"), "recipe_changed");
  CHECK_EQ(events[0].at("source"), "service");
  CHECK_EQ(events[0].at("recipe"), "AS-12UW4RYDTV02");
  CHECK_EQ(events[0].at("recipe_src"), "nvs");
  CHECK_EQ(events[0].at("recipe_ovr"), "24");
  CHECK_EQ(events[0].at("uart_cfg"), "3");
  CHECK_EQ(events[0].at("baud"), "9600");
  CHECK_EQ(events[0].at("persisted"), "true");
  CHECK_EQ(events[0].at("brand"), "mitsubishi");
  CHECK_EQ(events[0].size(), 10u);  // mac, event + 8

  RecipeChangedEvent reset;
  reset.source = "reset";
  reset.persisted = false;
  d.dispatch_recipe_changed(reset);
  CHECK_EQ(events[1].at("source"), "reset");
  CHECK_EQ(events[1].at("persisted"), "false");
  CHECK_EQ(events[1].at("recipe"), "");
  CHECK_EQ(events[1].at("brand"), "unknown");  // never empty on the wire
}

TEST_CASE(recipe_changed_brand_switch_is_latched_until_home_assistant_connects) {
  EventDispatcher d;
  std::vector<Event> events;
  d.set_event_sink([&](const std::string &, const Event &data) { events.push_back(data); });
  RecipeChangedEvent evt;
  evt.source = "brand_switch";
  evt.brand = "hisense";
  d.dispatch_recipe_changed(evt);
  CHECK(d.has_pending_recipe_changed());
  CHECK(d.has_pending_boot_alerts());
  CHECK_EQ(events.size(), 0u);
  d.on_client_connected();
  CHECK_EQ(events.size(), 1u);
  CHECK_EQ(events[0].at("source"), "brand_switch");
  CHECK_EQ(events[0].at("brand"), "hisense");  // the running (new) brand
  CHECK_FALSE(d.has_pending_recipe_changed());
  d.on_client_connected();
  CHECK_EQ(events.size(), 1u);  // once
}

TEST_CASE(bus_monitor_reports_recipe_changes_and_a_rejected_request_emits_nothing) {
  MemRecipeStore store;
  BusMonitor bus;
  bus.set_recipe_store(&store);
  bus.set_brand("mitsubishi");
  bus.set_compiled_base(2400, 1, 1);
  std::vector<std::pair<RecipeChangeSource, bool>> changes;
  bus.set_recipe_changed_callback([&](RecipeChangeSource s, bool persisted) { changes.emplace_back(s, persisted); });

  CHECK(bus.apply_recipe("r1", RECIPE_OVR_INV_RX, 0, 0, 0, true, false));
  CHECK_EQ(changes.size(), 1u);
  CHECK(changes[0].first == RecipeChangeSource::SERVICE);
  CHECK(changes[0].second);
  CHECK_EQ(bus.snapshot().recipe_id[0], 'r');  // the callback runs after the effective state changed

  CHECK_FALSE(bus.apply_recipe("this-recipe-id-is-way-too-long", RECIPE_OVR_INV_RX, 0, 0, 0, true, false));
  CHECK_EQ(changes.size(), 1u);  // rejected: log only

  store.fail_writes = true;  // applied live, but the NVS write failed
  CHECK_FALSE(bus.apply_recipe("r2", RECIPE_OVR_INV_TX, 0, 0, 0, false, true));
  CHECK_EQ(changes.size(), 2u);
  CHECK_FALSE(changes[1].second);

  bus.reset_config();
  CHECK_EQ(changes.size(), 3u);
  CHECK(changes[2].first == RecipeChangeSource::RESET);
  CHECK(changes[2].second);
}

TEST_CASE(verbose_debug_changed_event_carries_enabled) {
  EventDispatcher d;
  std::vector<Event> events;
  d.set_event_sink([&](const std::string &, const Event &data) { events.push_back(data); });
  d.dispatch_verbose_debug_changed({true});
  d.dispatch_verbose_debug_changed({false});
  CHECK_EQ(events.size(), 2u);
  CHECK_EQ(events[0].at("event"), "verbose_debug_changed");
  CHECK_EQ(events[0].at("enabled"), "true");
  CHECK_EQ(events[1].at("enabled"), "false");
  CHECK_EQ(events[0].size(), 3u);
}

TEST_CASE(removed_events_have_no_wire_name) {
  CHECK_EQ(std::string(openhvac_event_type_to_str(OpenHvacEventType::DEVICE_BOOT)), "device_boot");
  CHECK_EQ(std::string(openhvac_event_type_to_str(OpenHvacEventType::BUS_STATUS_CHANGED)), "bus_status_changed");
  CHECK_EQ(std::string(openhvac_event_type_to_str(OpenHvacEventType::RECIPE_CHANGED)), "recipe_changed");
  CHECK_EQ(std::string(openhvac_event_type_to_str(OpenHvacEventType::VERBOSE_DEBUG_CHANGED)), "verbose_debug_changed");
  CHECK_EQ(std::string(openhvac_event_type_to_str(OpenHvacEventType::TRIAL_EXTENDED)), "trial_extended");
}

TEST_CASE(profile_mismatch_carries_newest_known_and_detected) {
  EventPayload p;
  populate_event_payload(ProfileMismatchEvent{"1.0", "9.9"}, p);
  CHECK_EQ(std::string(p.find("newest_known")), "1.0");
  CHECK_EQ(std::string(p.find("detected")), "9.9");
  CHECK(p.find("expected") == nullptr);
}

// ==================================================================================================================
// The COMMIT / SWAP token fixes
// ==================================================================================================================

TEST_CASE(ota_started_seal_reports_the_live_wifi_gate_verdict_not_no_evidence) {
  TrialRig rig;
  rig.sys.poll_runtime(11000, true, true);  // Wi-Fi connected at 11 s, the 30 s probation has not been evaluated yet
  CHECK(rig.sys.seal_trial_for_ota(11000));
  CHECK_EQ(rig.sealed.size(), 1u);
  CHECK_EQ(std::string(rig.sealed[0].reason), "ota_started");
  CHECK_EQ(std::string(rig.sealed[0].wifi_gate), "connected");

  TrialRig offline;
  offline.sys.poll_runtime(11000, true, false);
  CHECK(offline.sys.seal_trial_for_ota(11000));
  CHECK_EQ(std::string(offline.sealed[0].wifi_gate), "no_evidence");
}
