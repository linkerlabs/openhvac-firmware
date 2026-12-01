// CoreCommands: the complete_setup and factory_reset service handlers, driven through injected ports (fakes for the NVS store, the
// recipe and Wi-Fi erases, the OTA-trial probe and the restart), with a real EventDispatcher capturing the acknowledgement events.
// The guards are tested as the pure check_factory_reset_request(). docs/indepth/setup_state_wp_setup1.md.

#include "framework/test_framework.h"
#include "modules/commands/core_commands.h"
#include "modules/events/event_dispatcher.h"
#include "modules/setup/setup_state.h"

#include <map>
#include <string>
#include <utility>
#include <vector>

using namespace esphome::openhvac_core;

namespace {

class MemStore : public SetupStore {
 public:
  bool has_value{false};
  uint8_t value{0};
  bool fail_write{false};
  bool fail_erase{false};
  size_t writes{0};
  bool read(uint8_t &v) override {
    if (!has_value) {
      return false;
    }
    v = value;
    return true;
  }
  bool write(uint8_t v) override {
    if (fail_write) {
      return false;
    }
    writes++;
    has_value = true;
    value = v;
    return true;
  }
  bool erase() override {
    if (fail_erase) {
      return false;
    }
    has_value = false;
    return true;
  }
};

// Everything a handler touches, with one ordered log of side effects.
struct Rig {
  MemStore store;
  SetupStateManager setup;
  EventDispatcher events;
  CoreCommands commands;
  std::vector<std::string> log;                       // "recipe", "wifi", "restart", "event:<source>" in call order
  std::vector<std::map<std::string, std::string>> sent;  // events that reached the sink
  bool trial{false};
  bool recipe_ok{true};
  bool wifi_ok{true};

  Rig() {
    setup.set_store(&store);
    setup.setup();
    events.set_event_sink([this](const std::string &, const std::map<std::string, std::string> &data) {
      sent.push_back(data);
      log.push_back("event:" + data.at("source"));
    });
    CoreCommands::Ports p;
    p.setup = &setup;
    p.events = &events;
    p.reset_recipe = [this]() {
      log.push_back("recipe");
      return recipe_ok;
    };
    p.erase_wifi_prefs = [this]() {
      log.push_back("wifi");
      return wifi_ok;
    };
    p.ota_trial_active = [this]() { return trial; };
    p.schedule_restart = [this]() { log.push_back("restart"); };
    commands.bind(std::move(p));
  }

  size_t count(const std::string &s) const {
    size_t n = 0;
    for (const auto &e : log) {
      if (e == s) {
        n++;
      }
    }
    return n;
  }
};

}  // namespace

// ---------------------------------------------------------------------------
// check_factory_reset_request (pure)
// ---------------------------------------------------------------------------

TEST_CASE(factory_reset_guards_run_in_a_fixed_order) {
  FactoryResetScope scope = FactoryResetScope::SETUP;
  // wrong confirm wins over everything else
  CHECK(check_factory_reset_request("nope", "bogus", true, scope) == FactoryResetRefusal::BAD_CONFIRM);
  CHECK(scope == FactoryResetScope::INVALID);
  CHECK(check_factory_reset_request(nullptr, "full", false, scope) == FactoryResetRefusal::BAD_CONFIRM);
  // then the scope
  CHECK(check_factory_reset_request("FACTORY_RESET", "bogus", true, scope) == FactoryResetRefusal::BAD_SCOPE);
  CHECK(check_factory_reset_request("FACTORY_RESET", nullptr, false, scope) == FactoryResetRefusal::BAD_SCOPE);
  // then the OTA trial, for scope full only
  CHECK(check_factory_reset_request("FACTORY_RESET", "full", true, scope) == FactoryResetRefusal::OTA_TRIAL);
  CHECK(scope == FactoryResetScope::INVALID);
  CHECK(check_factory_reset_request("FACTORY_RESET", "setup", true, scope) == FactoryResetRefusal::NONE);
  CHECK(scope == FactoryResetScope::SETUP);
  CHECK(check_factory_reset_request("FACTORY_RESET", "full", false, scope) == FactoryResetRefusal::NONE);
  CHECK(scope == FactoryResetScope::FULL);
}

// ---------------------------------------------------------------------------
// complete_setup
// ---------------------------------------------------------------------------

TEST_CASE(complete_setup_acknowledges_with_an_event_and_writes_once) {
  Rig r;
  r.commands.complete_setup();
  CHECK_EQ(r.sent.size(), 1u);
  CHECK_EQ(r.sent[0].at("event"), "setup_state_changed");
  CHECK_EQ(r.sent[0].at("state"), "configured");
  CHECK_EQ(r.sent[0].at("source"), "complete");
  CHECK_EQ(r.sent[0].at("changed"), "true");
  CHECK_EQ(r.sent[0].at("persisted"), "true");
  CHECK_EQ(r.store.writes, 1u);

  r.commands.complete_setup();  // idempotent: answered again, no second write
  CHECK_EQ(r.sent.size(), 2u);
  CHECK_EQ(r.sent[1].at("changed"), "false");
  CHECK_EQ(r.sent[1].at("persisted"), "true");
  CHECK_EQ(r.sent[1].at("state"), "configured");
  CHECK_EQ(r.store.writes, 1u);
}

TEST_CASE(complete_setup_reports_a_failed_write_and_stays_virgin) {
  Rig r;
  r.store.fail_write = true;
  r.commands.complete_setup();
  CHECK_EQ(r.sent.size(), 1u);
  CHECK_EQ(r.sent[0].at("state"), "virgin");
  CHECK_EQ(r.sent[0].at("changed"), "false");
  CHECK_EQ(r.sent[0].at("persisted"), "false");
  CHECK(r.setup.get_state() == SetupState::VIRGIN);
}

TEST_CASE(handlers_without_bound_ports_do_nothing) {
  CoreCommands unbound;
  unbound.complete_setup();
  unbound.request_factory_reset("FACTORY_RESET", "full");
  CHECK(true);  // reaching here without a crash is the assertion
}

// ---------------------------------------------------------------------------
// factory_reset
// ---------------------------------------------------------------------------

TEST_CASE(factory_reset_refused_calls_erase_nothing_and_emit_nothing) {
  Rig r;
  r.commands.complete_setup();
  r.sent.clear();
  r.log.clear();

  r.commands.request_factory_reset("wrong", "full");
  r.commands.request_factory_reset("FACTORY_RESET", "all");
  r.commands.request_factory_reset("FACTORY_RESET", "");
  r.trial = true;
  r.commands.request_factory_reset("FACTORY_RESET", "full");  // OTA probation: scope full refused

  CHECK_EQ(r.sent.size(), 0u);
  CHECK_EQ(r.log.size(), 0u);
  CHECK(r.setup.get_state() == SetupState::CONFIGURED);
  CHECK(r.store.has_value);
}

TEST_CASE(factory_reset_scope_setup_keeps_wifi_and_does_not_restart) {
  Rig r;
  r.commands.complete_setup();
  r.sent.clear();
  r.log.clear();

  r.commands.request_factory_reset("FACTORY_RESET", "setup");
  CHECK_EQ(r.sent.size(), 1u);
  CHECK_EQ(r.sent[0].at("state"), "virgin");
  CHECK_EQ(r.sent[0].at("source"), "reset_setup");
  CHECK_EQ(r.sent[0].at("changed"), "true");
  CHECK_EQ(r.sent[0].at("persisted"), "true");
  CHECK_EQ(r.count("recipe"), 1u);
  CHECK_EQ(r.count("wifi"), 0u);
  CHECK_EQ(r.count("restart"), 0u);
  CHECK(r.setup.get_state() == SetupState::VIRGIN);
  CHECK_FALSE(r.store.has_value);
}

TEST_CASE(factory_reset_scope_setup_is_allowed_during_an_ota_trial) {
  Rig r;
  r.commands.complete_setup();
  r.sent.clear();
  r.trial = true;
  r.commands.request_factory_reset("FACTORY_RESET", "setup");
  CHECK_EQ(r.sent.size(), 1u);
  CHECK_EQ(r.sent[0].at("source"), "reset_setup");
}

TEST_CASE(factory_reset_scope_full_erases_in_order_acknowledges_then_restarts) {
  Rig r;
  r.commands.complete_setup();
  r.sent.clear();
  r.log.clear();

  r.commands.request_factory_reset("FACTORY_RESET", "full");
  // recipe, then Wi-Fi last, the acknowledgement BEFORE the restart is scheduled
  CHECK_EQ(r.log.size(), 4u);
  CHECK_EQ(r.log[0], "recipe");
  CHECK_EQ(r.log[1], "wifi");
  CHECK_EQ(r.log[2], "event:reset_full");
  CHECK_EQ(r.log[3], "restart");
  CHECK_EQ(r.sent[0].at("state"), "virgin");
  CHECK_EQ(r.sent[0].at("persisted"), "true");
  CHECK(r.setup.get_state() == SetupState::VIRGIN);
}

TEST_CASE(factory_reset_full_failure_reports_persisted_false_and_never_restarts) {
  {
    Rig r;  // the recipe erase fails: Wi-Fi is NOT erased (the unit stays reachable), the flag is already gone
    r.commands.complete_setup();
    r.sent.clear();
    r.log.clear();
    r.recipe_ok = false;
    r.commands.request_factory_reset("FACTORY_RESET", "full");
    CHECK_EQ(r.sent.size(), 1u);
    CHECK_EQ(r.sent[0].at("source"), "reset_full");
    CHECK_EQ(r.sent[0].at("changed"), "true");
    CHECK_EQ(r.sent[0].at("persisted"), "false");
    CHECK_EQ(r.sent[0].at("state"), "virgin");
    CHECK_EQ(r.count("wifi"), 0u);
    CHECK_EQ(r.count("restart"), 0u);
  }
  {
    Rig r;  // the Wi-Fi erase fails: no restart either
    r.commands.complete_setup();
    r.sent.clear();
    r.log.clear();
    r.wifi_ok = false;
    r.commands.request_factory_reset("FACTORY_RESET", "full");
    CHECK_EQ(r.sent[0].at("persisted"), "false");
    CHECK_EQ(r.count("restart"), 0u);
  }
  {
    Rig r;  // the flag erase itself fails: nothing else is touched and the unit stays configured
    r.commands.complete_setup();
    r.sent.clear();
    r.log.clear();
    r.store.fail_erase = true;
    r.commands.request_factory_reset("FACTORY_RESET", "full");
    CHECK_EQ(r.sent[0].at("changed"), "false");
    CHECK_EQ(r.sent[0].at("persisted"), "false");
    CHECK_EQ(r.sent[0].at("state"), "configured");
    CHECK_EQ(r.count("recipe"), 0u);
    CHECK_EQ(r.count("wifi"), 0u);
    CHECK_EQ(r.count("restart"), 0u);
  }
}

TEST_CASE(factory_reset_from_virgin_still_resets_and_a_missing_erase_function_counts_as_failed) {
  Rig r;  // never completed
  r.commands.request_factory_reset("FACTORY_RESET", "setup");
  CHECK_EQ(r.count("recipe"), 1u);
  CHECK_EQ(r.sent[0].at("state"), "virgin");

  CoreCommands::Ports p;  // ports without erase functions
  p.setup = &r.setup;
  p.events = &r.events;
  p.schedule_restart = [&r]() { r.log.push_back("restart"); };
  r.commands.bind(std::move(p));
  r.sent.clear();
  r.log.clear();
  r.commands.request_factory_reset("FACTORY_RESET", "full");
  CHECK_EQ(r.sent[0].at("persisted"), "false");  // the recipe erase "failed": the function is missing
  CHECK_EQ(r.count("restart"), 0u);
}
