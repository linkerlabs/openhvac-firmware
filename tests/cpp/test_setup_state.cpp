// WP-SETUP-1: setup state (advisory onboarding flag), factory reset scopes, NVS statistics writer.
// docs/indepth/setup_state_wp_setup1.md. Fakes replace the NVS store and the two other-domain erases.

#include "framework/test_framework.h"
#include "key_recorder.h"
#include "modules/events/kv_payload.h"
#include "modules/events/openhvac_events.h"
#include "modules/hvac/hvac_config.h"
#include "modules/lifecycle/firmware_history.h"
#include "modules/setup/setup_state.h"
#include "modules/telemetry/field_groups.h"
#include "modules/telemetry/telemetry_dispatcher.h"
#include "modules/utils/bounded_json_writer.h"
#include "mock_json.h"

#include <string>
#include <vector>

using namespace esphome::openhvac_core;

namespace {

// One shared log so the erase ORDER across the store and the sink can be asserted.
struct Log {
  std::vector<std::string> entries;
  size_t count(const std::string &s) const {
    size_t n = 0;
    for (const auto &e : entries) {
      if (e == s) {
        n++;
      }
    }
    return n;
  }
};

class FakeStore : public SetupStore {
 public:
  explicit FakeStore(Log &log) : log_(log) {}
  bool has_value{false};
  uint8_t value{0};
  bool fail_write{false};
  bool fail_erase{false};
  bool fail_read{false};

  bool read(uint8_t &v) override {
    log_.entries.push_back("store.read");
    if (fail_read || !has_value) {
      return false;
    }
    v = value;
    return true;
  }
  bool write(uint8_t v) override {
    log_.entries.push_back("store.write");
    if (fail_write) {
      return false;
    }
    has_value = true;
    value = v;
    return true;
  }
  bool erase() override {
    log_.entries.push_back("store.erase");
    if (fail_erase) {
      return false;
    }
    has_value = false;
    return true;
  }

 private:
  Log &log_;
};

class FakeSink : public ResetSink {
 public:
  explicit FakeSink(Log &log) : log_(log) {}
  bool fail_hvac{false};
  bool fail_esphome{false};
  bool erase_hvac_cfg() override {
    log_.entries.push_back("sink.hvac_cfg");
    return !fail_hvac;
  }
  bool erase_esphome_prefs() override {
    log_.entries.push_back("sink.esphome");
    return !fail_esphome;
  }

 private:
  Log &log_;
};

struct Rig {
  Log log;
  FakeStore store{log};
  FakeSink sink{log};
  SetupStateManager mgr;
  Rig() { mgr.set_store(&store); }
};

}  // namespace

// ---------------------------------------------------------------------------
// Pure helpers
// ---------------------------------------------------------------------------

TEST_CASE(setup_state_only_the_magic_value_means_configured) {
  CHECK_EQ(SETUP_DONE_MAGIC, 0xA5u);
  CHECK(setup_state_from_record(true, 0xA5) == SetupState::CONFIGURED);
  CHECK(setup_state_from_record(true, 0x00) == SetupState::VIRGIN);
  CHECK(setup_state_from_record(true, 0x01) == SetupState::VIRGIN);
  CHECK(setup_state_from_record(true, 0xFF) == SetupState::VIRGIN);
  CHECK(setup_state_from_record(false, 0xA5) == SetupState::VIRGIN);  // unreadable NVS fails to virgin
  CHECK_EQ(std::string(setup_state_name(SetupState::VIRGIN)), "virgin");
  CHECK_EQ(std::string(setup_state_name(SetupState::CONFIGURED)), "configured");
}

TEST_CASE(setup_source_names_are_the_wire_values) {
  CHECK_EQ(std::string(setup_source_name(SetupChangeSource::COMPLETE)), "complete");
  CHECK_EQ(std::string(setup_source_name(SetupChangeSource::RESET_SETUP)), "reset_setup");
  CHECK_EQ(std::string(setup_source_name(SetupChangeSource::RESET_FULL)), "reset_full");
}

TEST_CASE(factory_reset_confirmation_is_an_exact_match) {
  CHECK(is_factory_reset_confirmed("FACTORY_RESET"));
  CHECK_FALSE(is_factory_reset_confirmed(nullptr));
  CHECK_FALSE(is_factory_reset_confirmed(""));
  CHECK_FALSE(is_factory_reset_confirmed("factory_reset"));
  CHECK_FALSE(is_factory_reset_confirmed("FACTORY_RESET "));
  CHECK_FALSE(is_factory_reset_confirmed(" FACTORY_RESET"));
  CHECK_FALSE(is_factory_reset_confirmed("FACTORY"));
}

TEST_CASE(factory_reset_scope_parses_only_setup_and_full) {
  CHECK(parse_factory_reset_scope("setup") == FactoryResetScope::SETUP);
  CHECK(parse_factory_reset_scope("full") == FactoryResetScope::FULL);
  CHECK(parse_factory_reset_scope(nullptr) == FactoryResetScope::INVALID);
  CHECK(parse_factory_reset_scope("") == FactoryResetScope::INVALID);
  CHECK(parse_factory_reset_scope("FULL") == FactoryResetScope::INVALID);
  CHECK(parse_factory_reset_scope("Setup") == FactoryResetScope::INVALID);
  CHECK(parse_factory_reset_scope("all") == FactoryResetScope::INVALID);
  CHECK(parse_factory_reset_scope("full ") == FactoryResetScope::INVALID);
}

TEST_CASE(setup_namespace_is_isolated_from_the_namespaces_that_get_erased) {
  CHECK_EQ(std::string(SetupStateManager::NAMESPACE), "ohv_setup");
  CHECK_EQ(std::string(SetupStateManager::KEY_DONE), "done");
  CHECK_NE(std::string(SetupStateManager::NAMESPACE), std::string(HvacConfigManager::NAMESPACE));
  CHECK_NE(std::string(SetupStateManager::NAMESPACE), std::string(FirmwareHistory::NAMESPACE));
  CHECK_NE(std::string(SetupStateManager::NAMESPACE), std::string(ESPHOME_PREFS_NAMESPACE));
  CHECK_EQ(std::string(ESPHOME_PREFS_NAMESPACE), "esphome");
}

// ---------------------------------------------------------------------------
// SetupStateManager: read once, complete once
// ---------------------------------------------------------------------------

TEST_CASE(setup_state_reads_the_store_once_at_setup_and_caches_it) {
  Rig r;
  r.mgr.setup();
  CHECK(r.mgr.get_state() == SetupState::VIRGIN);  // absent key
  CHECK_EQ(r.log.count("store.read"), 1u);
  r.mgr.get_state();
  r.mgr.get_state();
  CHECK_EQ(r.log.count("store.read"), 1u);  // never read again

  Rig configured;
  configured.store.has_value = true;
  configured.store.value = SETUP_DONE_MAGIC;
  configured.mgr.setup();
  CHECK(configured.mgr.get_state() == SetupState::CONFIGURED);

  Rig garbage;
  garbage.store.has_value = true;
  garbage.store.value = 0x42;
  garbage.mgr.setup();
  CHECK(garbage.mgr.get_state() == SetupState::VIRGIN);

  Rig unreadable;
  unreadable.store.has_value = true;
  unreadable.store.value = SETUP_DONE_MAGIC;
  unreadable.store.fail_read = true;
  unreadable.mgr.setup();
  CHECK(unreadable.mgr.get_state() == SetupState::VIRGIN);  // fails closed to virgin
}

TEST_CASE(complete_writes_exactly_once_and_a_second_call_touches_no_flash) {
  Rig r;
  r.mgr.setup();
  const SetupCompleteResult first = r.mgr.complete();
  CHECK(first.changed);
  CHECK(first.persisted);
  CHECK(first.state == SetupState::CONFIGURED);
  CHECK(r.mgr.get_state() == SetupState::CONFIGURED);
  CHECK_EQ(r.store.value, SETUP_DONE_MAGIC);
  CHECK_EQ(r.log.count("store.write"), 1u);

  const SetupCompleteResult second = r.mgr.complete();
  CHECK_FALSE(second.changed);
  CHECK(second.persisted);
  CHECK(second.state == SetupState::CONFIGURED);
  CHECK_EQ(r.log.count("store.write"), 1u);  // still one: the second call did not write
}

TEST_CASE(complete_on_a_unit_that_was_already_configured_at_boot_never_writes) {
  Rig r;
  r.store.has_value = true;
  r.store.value = SETUP_DONE_MAGIC;
  r.mgr.setup();
  const SetupCompleteResult res = r.mgr.complete();
  CHECK_FALSE(res.changed);
  CHECK(res.persisted);
  CHECK_EQ(r.log.count("store.write"), 0u);
}

TEST_CASE(complete_fails_closed_when_the_nvs_write_fails) {
  Rig r;
  r.store.fail_write = true;
  r.mgr.setup();
  const SetupCompleteResult res = r.mgr.complete();
  CHECK_FALSE(res.changed);
  CHECK_FALSE(res.persisted);
  CHECK(res.state == SetupState::VIRGIN);
  CHECK(r.mgr.get_state() == SetupState::VIRGIN);
  // Home Assistant may call again once the store works
  r.store.fail_write = false;
  const SetupCompleteResult retry = r.mgr.complete();
  CHECK(retry.changed);
  CHECK(retry.persisted);
}

TEST_CASE(a_garbage_value_is_treated_as_virgin_and_may_be_overwritten) {
  Rig r;
  r.store.has_value = true;
  r.store.value = 0x42;
  r.mgr.setup();
  const SetupCompleteResult res = r.mgr.complete();
  CHECK(res.changed);
  CHECK_EQ(r.store.value, SETUP_DONE_MAGIC);
}

// ---------------------------------------------------------------------------
// Factory reset
// ---------------------------------------------------------------------------

TEST_CASE(factory_reset_full_erases_flag_then_recipe_then_wifi_in_that_order) {
  Rig r;
  r.store.has_value = true;
  r.store.value = SETUP_DONE_MAGIC;
  r.mgr.setup();
  r.log.entries.clear();

  const FactoryResetResult res = r.mgr.factory_reset(FactoryResetScope::FULL, r.sink);
  CHECK(res.ok);
  CHECK(res.flag_erased);
  CHECK(res.state == SetupState::VIRGIN);
  CHECK(res.scope == FactoryResetScope::FULL);
  CHECK(r.mgr.get_state() == SetupState::VIRGIN);
  CHECK_FALSE(r.store.has_value);
  CHECK_EQ(r.log.entries.size(), 3u);
  CHECK_EQ(r.log.entries[0], "store.erase");
  CHECK_EQ(r.log.entries[1], "sink.hvac_cfg");
  CHECK_EQ(r.log.entries[2], "sink.esphome");  // Wi-Fi last
}

TEST_CASE(factory_reset_setup_never_touches_the_wifi_preferences) {
  Rig r;
  r.store.has_value = true;
  r.store.value = SETUP_DONE_MAGIC;
  r.mgr.setup();
  r.log.entries.clear();

  const FactoryResetResult res = r.mgr.factory_reset(FactoryResetScope::SETUP, r.sink);
  CHECK(res.ok);
  CHECK(res.state == SetupState::VIRGIN);
  CHECK_EQ(r.log.entries.size(), 2u);
  CHECK_EQ(r.log.entries[0], "store.erase");
  CHECK_EQ(r.log.entries[1], "sink.hvac_cfg");
  CHECK_EQ(r.log.count("sink.esphome"), 0u);
}

TEST_CASE(factory_reset_from_virgin_is_idempotent_and_still_erases_the_recipe) {
  Rig r;
  r.mgr.setup();
  r.log.entries.clear();
  const FactoryResetResult res = r.mgr.factory_reset(FactoryResetScope::FULL, r.sink);
  CHECK(res.ok);
  CHECK(res.flag_erased);
  CHECK_EQ(r.log.count("sink.hvac_cfg"), 1u);
  CHECK_EQ(r.log.count("sink.esphome"), 1u);
}

TEST_CASE(factory_reset_stops_at_the_first_failed_step) {
  {
    Rig r;  // flag erase fails: nothing else is touched, the state is unchanged
    r.store.has_value = true;
    r.store.value = SETUP_DONE_MAGIC;
    r.store.fail_erase = true;
    r.mgr.setup();
    r.log.entries.clear();
    const FactoryResetResult res = r.mgr.factory_reset(FactoryResetScope::FULL, r.sink);
    CHECK_FALSE(res.ok);
    CHECK_FALSE(res.flag_erased);
    CHECK(res.state == SetupState::CONFIGURED);
    CHECK(r.mgr.get_state() == SetupState::CONFIGURED);
    CHECK_EQ(r.log.count("sink.hvac_cfg"), 0u);
    CHECK_EQ(r.log.count("sink.esphome"), 0u);
  }
  {
    Rig r;  // recipe erase fails: Wi-Fi is NOT erased (the unit stays reachable), the flag is already gone
    r.store.has_value = true;
    r.store.value = SETUP_DONE_MAGIC;
    r.sink.fail_hvac = true;
    r.mgr.setup();
    r.log.entries.clear();
    const FactoryResetResult res = r.mgr.factory_reset(FactoryResetScope::FULL, r.sink);
    CHECK_FALSE(res.ok);
    CHECK(res.flag_erased);
    CHECK(res.state == SetupState::VIRGIN);
    CHECK(r.mgr.get_state() == SetupState::VIRGIN);
    CHECK_EQ(r.log.count("sink.esphome"), 0u);
  }
  {
    Rig r;  // Wi-Fi erase fails
    r.sink.fail_esphome = true;
    r.mgr.setup();
    const FactoryResetResult res = r.mgr.factory_reset(FactoryResetScope::FULL, r.sink);
    CHECK_FALSE(res.ok);
    CHECK(res.flag_erased);
  }
}

TEST_CASE(factory_reset_with_an_invalid_scope_erases_nothing) {
  Rig r;
  r.store.has_value = true;
  r.store.value = SETUP_DONE_MAGIC;
  r.mgr.setup();
  r.log.entries.clear();
  const FactoryResetResult res = r.mgr.factory_reset(FactoryResetScope::INVALID, r.sink);
  CHECK_FALSE(res.ok);
  CHECK_FALSE(res.flag_erased);
  CHECK_EQ(r.log.entries.size(), 0u);
  CHECK(r.mgr.get_state() == SetupState::CONFIGURED);
}

// ---------------------------------------------------------------------------
// Event, device_boot key and telemetry writers
// ---------------------------------------------------------------------------

TEST_CASE(setup_state_changed_event_payload_keys_and_values) {
  SetupStateChangedEvent e;
  e.state = "configured";
  e.source = "complete";
  e.changed = true;
  e.persisted = true;
  EventPayload p;
  populate_event_payload(e, p);
  CHECK_EQ(p.size(), 4u);
  CHECK_EQ(std::string(p.find("state")), "configured");
  CHECK_EQ(std::string(p.find("source")), "complete");
  CHECK_EQ(std::string(p.find("changed")), "true");
  CHECK_EQ(std::string(p.find("persisted")), "true");
  CHECK_FALSE(p.overflow());
  CHECK_EQ(std::string(openhvac_event_type_to_str(OpenHvacEventType::SETUP_STATE_CHANGED)), "setup_state_changed");

  SetupStateChangedEvent failed;  // the defaults are the safe ones: virgin, complete, not changed
  failed.persisted = false;
  EventPayload q;
  populate_event_payload(failed, q);
  CHECK_EQ(std::string(q.find("state")), "virgin");
  CHECK_EQ(std::string(q.find("changed")), "false");
  CHECK_EQ(std::string(q.find("persisted")), "false");
}

TEST_CASE(setup_state_writer_puts_one_key) {
  KeyRecorder r;
  write_setup_state("virgin", r);
  CHECK_EQ(r.keys.size(), 1u);
  CHECK_EQ(r.keys[0], "setup_state");
}

TEST_CASE(nvs_stats_writer_puts_all_four_keys_in_a_payload) {
  KeyRecorder r;
  write_nvs_stats({42u, 458u, 504u, 4u}, r);
  CHECK_EQ(r.keys.size(), 4u);
  CHECK_EQ(r.keys[0], "nvs_used");
  CHECK_EQ(r.keys[1], "nvs_free");
  CHECK_EQ(r.keys[2], "nvs_total");
  CHECK_EQ(r.keys[3], "nvs_ns");

  EventPayload p;
  write_nvs_stats({42u, 458u, 504u, 4u}, p);
  CHECK_EQ(std::string(p.find("nvs_used")), "42");
  CHECK_EQ(std::string(p.find("nvs_total")), "504");
}

TEST_CASE(system_slice_carries_setup_state_and_the_nvs_keys_only_when_the_read_worked) {
  SystemTelemetrySlice slice;
  slice.setup_state = "configured";
  KeyRecorder without;
  slice.serialize(without);
  bool has_setup = false;
  for (const auto &k : without.keys) {
    CHECK(k.rfind("nvs_", 0) != 0);  // has_nvs is false: none of the four keys
    if (k == "setup_state") {
      has_setup = true;
    }
  }
  CHECK(has_setup);

  slice.has_nvs = true;
  slice.nvs = {42u, 458u, 504u, 4u};
  KeyRecorder with;
  slice.serialize(with);
  CHECK_EQ(with.keys.size(), without.keys.size() + 4u);
  CHECK_EQ(with.keys.back(), "nvs_ns");
}

TEST_CASE(system_slice_with_every_conditional_key_stays_under_512_bytes) {
  PlatformSnapshot snap;
  snap.setup_state = SetupState::CONFIGURED;
  snap.health.free_heap = 120 * 1024;
  snap.health.min_free_heap = 100 * 1024;
  snap.health.max_block = 60 * 1024;
  snap.health.frag_pct = 33;
  snap.health.core_temp_c = 48.5f;
  SystemTelemetrySlice slice = SystemTelemetrySlice::capture(snap);
  slice.has_nvs = true;  // the host cannot read NVS: force the worst case
  slice.nvs = {4294967295u, 4294967295u, 4294967295u, 4294967295u};
  MockJsonObject root;
  auto w = make_bounded_writer<512>(root, "system");
  slice.serialize(w);
  CHECK_FALSE(w.is_overflowed());
}

TEST_CASE(system_slice_default_state_is_virgin_and_follows_the_snapshot) {
  PlatformSnapshot snap;
  CHECK_EQ(std::string(SystemTelemetrySlice::capture(snap).setup_state), "virgin");
  snap.setup_state = SetupState::CONFIGURED;
  CHECK_EQ(std::string(SystemTelemetrySlice::capture(snap).setup_state), "configured");
}
