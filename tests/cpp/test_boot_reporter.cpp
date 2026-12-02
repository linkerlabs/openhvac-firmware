#include "framework/test_framework.h"
#include "test_helpers.h"
#include "modules/lifecycle/boot_reporter.h"
#include "modules/lifecycle/system_rtc_store.h"
#include <string>
#include <vector>

using namespace esphome::openhvac_core;

namespace {

class StampStore : public FirmwareHistoryStore {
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

struct Rig {
  StampStore store;
  EventDispatcher events;
  SystemLifecycle lifecycle;
  OtaSlotManager ota;
  BusMonitor bus;
  HardwareIdentity identity;
  BootReporter reporter;
  std::vector<std::string> tokens;
  uint32_t random{0};

  Rig() {
    test::reset_test_rtc();
    BootReporter::Ports ports;
    ports.events = &events;
    ports.lifecycle = &lifecycle;
    ports.ota = &ota;
    ports.bus = &bus;
    ports.identity = &identity;
    ports.snapshot = []() { return PlatformSnapshot{}; };
    ports.emit_token = [this](const char *line, size_t len) { this->tokens.emplace_back(line, len); };
    ports.running_image = []() {
      return make_firmware_identity("hisense", "0.1.0", "abc1234", 1795900000u, "0123456789abcdef");
    };
    ports.random32 = [this]() { return ++this->random; };
    reporter.bind(std::move(ports));
    reporter.history().set_store(&store);
  }
  ~Rig() { test::reset_test_rtc(); }

  void boot() {
    reporter.load_firmware_history();
    reporter.detect_firmware_change();
  }
  size_t count(const char *needle) const {
    size_t n = 0;
    for (const auto &t : tokens) n += t.find(needle) != std::string::npos;
    return n;
  }
};

}  // namespace

TEST_CASE(boot_reporter_stamps_the_history_only_on_the_first_delivery) {
  Rig rig;
  rig.boot();
  CHECK(rig.reporter.image_is_new());
  CHECK(rig.reporter.boot_change().kind == FirmwareChangeKind::FIRST_INSTALL);
  CHECK_EQ(rig.store.writes, 0);  // nothing is written until Home Assistant has the change
  rig.reporter.on_device_boot_delivered();
  CHECK_EQ(rig.store.writes, 1);
  rig.reporter.on_device_boot_delivered();
  CHECK_EQ(rig.store.writes, 1);
  CHECK_EQ(rig.count("stamped=1"), 1u);
  CHECK_EQ(rig.count("stamped=0"), 1u);
}

TEST_CASE(boot_reporter_knows_the_image_it_already_handled) {
  Rig rig;
  rig.store.has = sha_hex_to_stamp("0123456789abcdef", rig.store.stamp);
  rig.boot();
  CHECK_FALSE(rig.reporter.image_is_new());
  CHECK(rig.reporter.boot_change().kind == FirmwareChangeKind::NONE);
  rig.reporter.on_device_boot_delivered();
  CHECK_EQ(rig.store.writes, 0);
}

TEST_CASE(boot_reporter_writes_change_then_prev_on_a_plain_boot) {
  Rig rig;
  rig.boot();
  rig.reporter.dispatch_boot_verdicts();
  CHECK_EQ(rig.tokens.size(), 2u);
  CHECK(rig.tokens.at(0).find("[OPENHVAC:CHANGE] kind=first_install") != std::string::npos);
  CHECK(rig.tokens.at(1).find("[OPENHVAC:PREV]") != std::string::npos);
}

TEST_CASE(boot_reporter_keeps_one_boot_id_for_the_whole_boot) {
  Rig rig;
  rig.boot();
  EventPayload first, second;
  rig.reporter.fill_device_boot(first);
  rig.reporter.fill_device_boot(second);
  CHECK(first.find("boot_id") != nullptr);
  CHECK_EQ(std::string(first.find("boot_id")), std::string(second.find("boot_id")));
  CHECK_EQ(rig.random, 2u);  // drawn once, two words
}

TEST_CASE(boot_reporter_commit_without_a_foreign_recipe_changes_nothing) {
  Rig rig;
  rig.boot();
  rig.reporter.on_image_committed();
  CHECK_FALSE(rig.reporter.recipe_cleared());
}
