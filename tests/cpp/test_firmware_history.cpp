#include "framework/test_framework.h"
#include "test_helpers.h"
#include "mock_json.h"
#include "esphome/core/hal.h"
#include "modules/events/event_dispatcher.h"
#include "modules/lifecycle/firmware_history.h"
#include "modules/lifecycle/ota_slot_manager.h"
#include "modules/lifecycle/system_lifecycle.h"
#include "modules/platform_snapshot.h"
#include "modules/telemetry/telemetry_dispatcher.h"
#include <map>
#include <vector>
#include <cstdio>
#include <cstring>
#include <string>

using namespace esphome::openhvac_core;

namespace {

// A deterministic 16-hex-digit SHA derived from the identity text, so two different identities never share a SHA and
// the same identity always does (the real build SHA is unrelated to brand/version/commit, this is only a test double).
std::string sha_for(const char *brand, const char *version, const char *commit) {
  uint64_t h = 1469598103934665603ull;  // FNV-1a
  for (const char *part : {brand, version, commit}) {
    for (const char *c = part; c != nullptr && *c != '\0'; ++c) {
      h = (h ^ static_cast<uint8_t>(*c)) * 1099511628211ull;
    }
    h = (h ^ 0x7Cu) * 1099511628211ull;
  }
  char buf[17];
  snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(h));
  return buf;
}

FirmwareIdentity fw(const char *brand, const char *version, const char *commit, uint32_t built = 0,
                    const char *sha = nullptr) {
  const std::string derived = sha_for(brand, version, commit);
  return make_firmware_identity(brand, version, commit, built, sha != nullptr ? sha : derived.c_str());
}

uint64_t stamp_of(const FirmwareIdentity &id) {
  uint64_t stamp = 0;
  CHECK(sha_hex_to_stamp(id.sha, stamp));
  return stamp;
}

// How `running` differs from `before`, where `before` is what the other slot holds and the stored stamp is stale.
FirmwareChange change_from(const FirmwareIdentity &before, const FirmwareIdentity &running) {
  const uint64_t stale = stamp_of(running) ^ 0x1u;
  return classify_firmware_change(&stale, running, &before, false, false);
}

// Parsed comparison of two version strings: <0, 0, >0 (test fails if either does not parse).
int cmp(const char *a, const char *b) {
  SemVer va, vb;
  CHECK(parse_semver(a, va));
  CHECK(parse_semver(b, vb));
  return compare_semver(va, vb);
}

class MemHistoryStore : public FirmwareHistoryStore {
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

}  // namespace

// ------------------------------------------------------------------------------
// SemVer
// ------------------------------------------------------------------------------

TEST_CASE(test_semver_parse_accepts_and_rejects) {
  SemVer v;
  CHECK(parse_semver("1.2.3", v));
  CHECK_EQ(v.major, 1u);
  CHECK_EQ(v.minor, 2u);
  CHECK_EQ(v.patch, 3u);
  CHECK_EQ(v.pre_len, 0u);

  CHECK(parse_semver("v0.1.0-alpha.6", v));  // leading v ignored
  CHECK_EQ(v.minor, 1u);
  CHECK_EQ(std::string(v.pre, v.pre_len), "alpha.6");

  CHECK(parse_semver("1.0.0-rc.1+build.5", v));  // build metadata is skipped, not part of the pre-release
  CHECK_EQ(std::string(v.pre, v.pre_len), "rc.1");
  CHECK(parse_semver("1.0.0+sha.abc", v));
  CHECK_EQ(v.pre_len, 0u);

  CHECK_FALSE(parse_semver(nullptr, v));
  CHECK_FALSE(parse_semver("", v));
  CHECK_FALSE(parse_semver("dev", v));
  CHECK_FALSE(parse_semver("1.2", v));
  CHECK_FALSE(parse_semver("1.2.x", v));
  CHECK_FALSE(parse_semver("1.2.3-", v));
  CHECK_FALSE(parse_semver("1.2.3-a..b", v));
  CHECK_FALSE(parse_semver("1.2.3-a.", v));
  CHECK_FALSE(parse_semver("1.2.3+", v));
  CHECK_FALSE(parse_semver("1.2.3 ", v));
  CHECK_FALSE(parse_semver("1.2.3.4", v));
  CHECK_FALSE(parse_semver("1234567890.0.0", v));  // would overflow uint32
}

TEST_CASE(test_semver_precedence_table) {
  // SemVer 2.0 section 11 ordering, one adjacent pair per line.
  CHECK(cmp("0.1.0-alpha.6", "0.1.0-alpha.10") < 0);  // numeric identifiers compare by value, not text
  CHECK(cmp("0.1.0-alpha.10", "0.1.0-beta") < 0);     // alphanumeric lexical order
  CHECK(cmp("0.1.0-beta", "0.1.0") < 0);              // a release outranks its pre-releases
  CHECK(cmp("0.1.0", "0.1.1") < 0);
  CHECK(cmp("0.1.9", "0.2.0") < 0);
  CHECK(cmp("0.9.9", "1.0.0") < 0);
  CHECK(cmp("1.0.0-alpha", "1.0.0-alpha.1") < 0);     // more identifiers is higher
  CHECK(cmp("1.0.0-alpha.1", "1.0.0-alpha.beta") < 0);  // numeric below alphanumeric
  CHECK(cmp("1.0.0-alpha.beta", "1.0.0-beta") < 0);
  CHECK(cmp("1.0.0-beta.2", "1.0.0-beta.11") < 0);
  CHECK(cmp("1.0.0-beta.11", "1.0.0-rc.1") < 0);
  CHECK(cmp("1.0.0-rc.1", "1.0.0") < 0);
  CHECK(cmp("2.0.0", "10.0.0") < 0);                  // numeric, not lexical

  CHECK_EQ(cmp("v1.2.3", "1.2.3"), 0);                // leading v is ignored
  CHECK_EQ(cmp("1.0.0+a", "1.0.0+b"), 0);             // build metadata is ignored
  CHECK(cmp("0.1.0-alpha.10", "0.1.0-alpha.6") > 0);
  CHECK(cmp("1.0.0", "1.0.0-rc.1") > 0);
}

// ------------------------------------------------------------------------------
// Classification: one test row per rule, then the precedence collisions
// ------------------------------------------------------------------------------

namespace {

enum class Stored { NO_KEY, SAME, OTHER };  // the NVS last_sha relative to the running image

struct ClassifyRow {
  const char *name;
  Stored stored;
  FirmwareIdentity running;
  bool has_other;
  FirmwareIdentity other;
  bool rolled_back;
  bool manual_revert;
  FirmwareChangeKind expected;
  bool expect_from;
  const char *expect_from_version;
};

FirmwareChange run_row(const ClassifyRow &r) {
  uint64_t stored_value = 0;
  const uint64_t *stored = nullptr;
  if (r.stored == Stored::SAME) {
    stored_value = stamp_of(r.running);
    stored = &stored_value;
  } else if (r.stored == Stored::OTHER) {
    stored_value = stamp_of(r.running) ^ 0x1u;
    stored = &stored_value;
  }
  return classify_firmware_change(stored, r.running, r.has_other ? &r.other : nullptr, r.rolled_back, r.manual_revert);
}

}  // namespace

TEST_CASE(test_classify_firmware_change_table) {
  const FirmwareIdentity his5 = fw("hisense", "0.1.0-alpha.5", "aaaaaaa");
  const FirmwareIdentity mit6 = fw("mitsubishi", "0.1.0-alpha.6", "bbbbbbb");
  const FirmwareIdentity mit10 = fw("mitsubishi", "0.1.0-alpha.10", "ccccccc");
  const FirmwareIdentity mit_rel = fw("mitsubishi", "0.1.0", "ddddddd");
  const FirmwareIdentity none{};
  const Stored NOKEY = Stored::NO_KEY;
  const Stored SAME = Stored::SAME;
  const Stored DIFF = Stored::OTHER;

  const ClassifyRow rows[] = {
      // name                       stored running  other?  other  rb     rev    expected                              from?  from_version
      // Rule 1: the stored stamp equals the running one: handled already, nothing is reported again.
      {"rule1 same stamp",          SAME,  mit6,    false,  none,  false, false, FirmwareChangeKind::NONE,             false, ""},
      {"rule1 beats rolled_back",   SAME,  mit6,    true,   mit10, true,  false, FirmwareChangeKind::NONE,             false, ""},
      {"rule1 beats revert",        SAME,  mit6,    true,   his5,  false, true,  FirmwareChangeKind::NONE,             false, ""},
      {"rule1 beats everything",    SAME,  mit6,    true,   his5,  true,  true,  FirmwareChangeKind::NONE,             false, ""},
      // Rule 2: rollback (from = the failed image in the other slot)
      {"rule2 rollback",            DIFF,  mit6,    true,   mit10, true,  false, FirmwareChangeKind::ROLLBACK,         true,  "0.1.0-alpha.10"},
      {"rule2 rollback no key",     NOKEY, mit6,    true,   mit10, true,  false, FirmwareChangeKind::ROLLBACK,         true,  "0.1.0-alpha.10"},
      {"rule2 rollback no other",   DIFF,  mit6,    false,  none,  true,  false, FirmwareChangeKind::ROLLBACK,         false, ""},
      {"rule2 beats brand",         DIFF,  mit6,    true,   his5,  true,  false, FirmwareChangeKind::ROLLBACK,         true,  "0.1.0-alpha.5"},
      {"rule2 beats revert",        DIFF,  mit6,    true,   mit10, true,  true,  FirmwareChangeKind::ROLLBACK,         true,  "0.1.0-alpha.10"},
      // Rule 3: manual revert
      {"rule3 revert",              DIFF,  mit6,    true,   his5,  false, true,  FirmwareChangeKind::REVERT,           true,  "0.1.0-alpha.5"},
      {"rule3 beats brand",         DIFF,  mit6,    true,   his5,  false, true,  FirmwareChangeKind::REVERT,           true,  "0.1.0-alpha.5"},
      {"rule3 beats first install", NOKEY, mit6,    false,  none,  false, true,  FirmwareChangeKind::REVERT,           false, ""},
      // Rule 4: nothing known ran before
      {"rule4 no key, no other",    NOKEY, mit6,    false,  none,  false, false, FirmwareChangeKind::FIRST_INSTALL,    false, ""},
      {"rule4 key, no other",       DIFF,  mit6,    false,  none,  false, false, FirmwareChangeKind::FIRST_INSTALL,    false, ""},
      // No key but a readable other slot: classified by comparing with it (a board that ran older firmware)
      {"no key, other: update",     NOKEY, mit10,   true,   mit6,  false, false, FirmwareChangeKind::UPDATE,           true,  "0.1.0-alpha.6"},
      {"no key, other: brand",      NOKEY, mit6,    true,   his5,  false, false, FirmwareChangeKind::BRAND_SWITCH,     true,  "0.1.0-alpha.5"},
      {"no key, other: identical",  NOKEY, mit6,    true,   mit6,  false, false, FirmwareChangeKind::NONE,             false, ""},
      // Rule 5: brand
      {"rule5 brand switch",        DIFF,  mit6,    true,   his5,  false, false, FirmwareChangeKind::BRAND_SWITCH,     true,  "0.1.0-alpha.5"},
      {"rule5 beats version",       DIFF,  mit6,    true,   fw("hisense", "9.9.9", "aaaaaaa"), false, false,
                                                                                 FirmwareChangeKind::BRAND_SWITCH,     true,  "9.9.9"},
      // Rule 6: version
      {"rule6 update",              DIFF,  mit10,   true,   mit6,  false, false, FirmwareChangeKind::UPDATE,           true,  "0.1.0-alpha.6"},
      {"rule6 update to release",   DIFF,  mit_rel, true,   mit10, false, false, FirmwareChangeKind::UPDATE,           true,  "0.1.0-alpha.10"},
      {"rule6 downgrade",           DIFF,  mit6,    true,   mit10, false, false, FirmwareChangeKind::DOWNGRADE,        true,  "0.1.0-alpha.10"},
      {"rule6 downgrade release",   DIFF,  mit10,   true,   mit_rel, false, false, FirmwareChangeKind::DOWNGRADE,      true,  "0.1.0"},
      {"rule6 beats SHA",           DIFF,  fw("mitsubishi", "0.1.0-alpha.10", "x", 0, "2222222222222222"), true,
                                           fw("mitsubishi", "0.1.0-alpha.6", "x", 0, "1111111111111111"), false, false,
                                                                                 FirmwareChangeKind::UPDATE,           true,  "0.1.0-alpha.6"},
      // Rule 7: same version, other commit or other SHA
      {"rule7 rebuild (commit)",    DIFF,  fw("mitsubishi", "0.1.0-alpha.6", "eeeeeee"), true, mit6, false, false,
                                                                                 FirmwareChangeKind::REBUILD,          true,  "0.1.0-alpha.6"},
      {"rule7 unparsable version",  DIFF,  fw("mitsubishi", "dev", "2222222"), true, fw("mitsubishi", "dev", "1111111"), false, false,
                                                                                 FirmwareChangeKind::REBUILD,          true,  "dev"},
      {"rule7 same commit, other SHA", DIFF, fw("mitsubishi", "0.1.0-alpha.6", "c5601c3-dirty", 0, "50b7150d00000000"), true,
                                           fw("mitsubishi", "0.1.0-alpha.6", "c5601c3-dirty", 0, "cab92a4b00000000"), false, false,
                                                                                 FirmwareChangeKind::REBUILD,          true,  "0.1.0-alpha.6"},
      // Rule 8: identical images (a stale key, e.g. the other slot was copied from the same build)
      {"rule8 identical",           DIFF,  fw("mitsubishi", "0.1.0-alpha.6", "c5601c3-dirty", 0, "cab92a4b00000000"), true,
                                           fw("mitsubishi", "0.1.0-alpha.6", "c5601c3-dirty", 0, "cab92a4b00000000"), false, false,
                                                                                 FirmwareChangeKind::NONE,             false, ""},
      {"rule8 unparsable same",     DIFF,  fw("mitsubishi", "dev", "1111111"), true, fw("mitsubishi", "dev", "1111111"), false, false,
                                                                                 FirmwareChangeKind::NONE,             false, ""},
  };

  for (const ClassifyRow &r : rows) {
    const FirmwareChange c = run_row(r);
    if (c.kind != r.expected) {
      printf("[classify] row '%s': got %s expected %s\n", r.name, firmware_change_kind_str(c.kind),
             firmware_change_kind_str(r.expected));
    }
    CHECK(c.kind == r.expected);
    CHECK_EQ(c.has_from, r.expect_from);
    if (r.expect_from) {
      CHECK_EQ(std::string(c.from.version), std::string(r.expect_from_version));
      CHECK(c.from.has_sha());  // the other slot's SHA travels with every from_* field
    }
  }
}

TEST_CASE(test_is_new_image_since_last_boot) {
  const FirmwareIdentity running = fw("mitsubishi", "0.1.0-alpha.6", "bbbbbbb");
  const uint64_t same = stamp_of(running);
  const uint64_t other = same + 1;
  CHECK(is_new_image_since_last_boot(nullptr, running));  // no key
  CHECK(is_new_image_since_last_boot(&other, running));
  CHECK_FALSE(is_new_image_since_last_boot(&same, running));
  // An image whose SHA cannot be read can never be proven handled.
  CHECK(is_new_image_since_last_boot(&same, make_firmware_identity("mitsubishi", "0.1.0", "x", 0, nullptr)));
}

TEST_CASE(test_sha_stamp_parsing) {
  uint64_t v = 0;
  CHECK(sha_hex_to_stamp("0123456789abcdef", v));
  CHECK_EQ(v, 0x0123456789abcdefull);
  CHECK(sha_hex_to_stamp("FFFFFFFFFFFFFFFF", v));
  CHECK_EQ(v, 0xFFFFFFFFFFFFFFFFull);
  v = 77;
  CHECK_FALSE(sha_hex_to_stamp(nullptr, v));
  CHECK_FALSE(sha_hex_to_stamp("", v));
  CHECK_FALSE(sha_hex_to_stamp("0123456789abcde", v));    // 15 digits
  CHECK_FALSE(sha_hex_to_stamp("0123456789abcdef0", v));  // 17 digits
  CHECK_FALSE(sha_hex_to_stamp("0123456789abcdeg", v));   // not hex
  CHECK_EQ(v, 77u);                                        // a failed parse never writes the output
}

TEST_CASE(test_classify_brand_comparison_is_normalized) {
  // "openhvac-daikin" and "Daikin" are the same brand: no false brand switch.
  const FirmwareIdentity before = fw("openhvac-daikin", "0.1.0", "aaaaaaa");
  const FirmwareIdentity running = fw("Daikin", "0.1.1", "bbbbbbb");
  CHECK(change_from(before, running).kind == FirmwareChangeKind::UPDATE);
}

TEST_CASE(test_firmware_change_kind_strings) {
  CHECK_EQ(std::string(firmware_change_kind_str(FirmwareChangeKind::NONE)), "none");
  CHECK_EQ(std::string(firmware_change_kind_str(FirmwareChangeKind::FIRST_INSTALL)), "first_install");
  CHECK_EQ(std::string(firmware_change_kind_str(FirmwareChangeKind::UPDATE)), "update");
  CHECK_EQ(std::string(firmware_change_kind_str(FirmwareChangeKind::DOWNGRADE)), "downgrade");
  CHECK_EQ(std::string(firmware_change_kind_str(FirmwareChangeKind::REBUILD)), "rebuild");
  CHECK_EQ(std::string(firmware_change_kind_str(FirmwareChangeKind::BRAND_SWITCH)), "brand_switch");
  CHECK_EQ(std::string(firmware_change_kind_str(FirmwareChangeKind::ROLLBACK)), "rollback");
  CHECK_EQ(std::string(firmware_change_kind_str(FirmwareChangeKind::REVERT)), "revert");
}

// ------------------------------------------------------------------------------
// The NVS stamp
// ------------------------------------------------------------------------------

TEST_CASE(test_identity_copy_truncates_and_terminates) {
  const FirmwareIdentity id = fw("a-very-long-brand-name-here", "1", "2");
  CHECK_EQ(strlen(id.brand), FW_BRAND_LEN - 1);
  CHECK_EQ(id.brand[FW_BRAND_LEN - 1], '\0');
  const FirmwareIdentity empty = fw(nullptr, nullptr, nullptr);
  CHECK(empty.is_empty());
}

TEST_CASE(test_history_writes_only_when_the_image_differs) {
  MemHistoryStore store;
  FirmwareHistory history;
  history.set_store(&store);
  const FirmwareIdentity v6 = fw("mitsubishi", "0.1.0-alpha.6", "bbbbbbb", 100);

  // Fresh device: no key, so the first boot writes it.
  uint64_t stored = 0;
  CHECK_FALSE(history.load_last_stamp(stored));
  CHECK(history.remember_running(v6, nullptr));
  CHECK_EQ(store.writes, 1);
  CHECK_EQ(store.stamp, stamp_of(v6));

  // Normal reboot of the same image: the stored stamp matches, flash untouched (even if build_time differs).
  CHECK(history.load_last_stamp(stored));
  CHECK_FALSE(history.remember_running(fw("mitsubishi", "0.1.0-alpha.6", "bbbbbbb", 999), &stored));
  CHECK_EQ(store.writes, 1);

  // New image: written once.
  const FirmwareIdentity v7 = fw("mitsubishi", "0.1.0-alpha.7", "ccccccc", 200);
  CHECK(history.remember_running(v7, &stored));
  CHECK_EQ(store.writes, 2);
  CHECK(history.load_last_stamp(stored));
  CHECK_EQ(stored, stamp_of(v7));
  CHECK_FALSE(history.remember_running(v7, &stored));
  CHECK_EQ(store.writes, 2);
}

TEST_CASE(test_history_never_stores_an_unreadable_sha) {
  MemHistoryStore store;
  FirmwareHistory history;
  history.set_store(&store);
  CHECK_FALSE(history.remember_running(make_firmware_identity("mitsubishi", "0.1.0", "x", 0, nullptr), nullptr));
  CHECK_EQ(store.writes, 0);
  CHECK_FALSE(store.has);
}

TEST_CASE(test_nvs_store_layout_is_one_native_u64_key) {
  CHECK_EQ(std::string(FirmwareHistory::NAMESPACE), "fw_history");
  CHECK_EQ(std::string(FirmwareHistory::KEY_LAST_SHA), "last_sha");
}

// One simulated device life: the history decides each boot, exactly as OpenHVACCore does (load stamp, classify with
// the other slot only for a new image, then remember). Proves a one-shot event is reported once and never repeated.
namespace {

struct SimDevice {
  MemHistoryStore store;
  FirmwareHistory history;
  SimDevice() { history.set_store(&store); }

  FirmwareChange boot(const FirmwareIdentity &running, const FirmwareIdentity *other, bool rolled_back = false,
                      bool revert = false) {
    uint64_t stamp = 0;
    const bool has = history.load_last_stamp(stamp);
    const uint64_t *stored = has ? &stamp : nullptr;
    const bool is_new = is_new_image_since_last_boot(stored, running);
    const FirmwareChange c = classify_firmware_change(stored, running, is_new ? other : nullptr, rolled_back, revert);
    history.remember_running(running, stored);
    return c;
  }
};

}  // namespace

TEST_CASE(test_rollback_is_reported_once_then_none) {
  SimDevice dev;
  const FirmwareIdentity good = fw("mitsubishi", "0.1.0-alpha.6", "aaaaaaa");
  const FirmwareIdentity bad = fw("mitsubishi", "0.1.0-alpha.7", "bbbbbbb");

  // Day 1: the good image runs, the other slot is empty.
  CHECK(dev.boot(good, nullptr).kind == FirmwareChangeKind::FIRST_INSTALL);
  CHECK(dev.boot(good, nullptr).kind == FirmwareChangeKind::NONE);

  // OTA of the bad image: it boots, is remembered, then fails its trial. The other slot holds the good image.
  const FirmwareChange update = dev.boot(bad, &good);
  CHECK(update.kind == FirmwareChangeKind::UPDATE);
  CHECK_EQ(std::string(update.from.version), "0.1.0-alpha.6");

  // The bootloader falls back to the good image; the bad one (now condemned) sits in the other slot.
  const FirmwareChange rollback = dev.boot(good, &bad, /*rolled_back=*/true);
  CHECK(rollback.kind == FirmwareChangeKind::ROLLBACK);
  CHECK(rollback.has_from);
  CHECK_EQ(std::string(rollback.from.version), "0.1.0-alpha.7");
  CHECK_EQ(std::string(rollback.from.sha), std::string(bad.sha));

  // Every later boot: the persistent otadata state still looks like a rollback (flagged again by the lifecycle's
  // persistent-state path), but the history already handled this image, so it is not reported again.
  for (int i = 0; i < 3; i++) {
    CHECK(dev.boot(good, &bad, /*rolled_back=*/true).kind == FirmwareChangeKind::NONE);
    CHECK(dev.boot(good, &bad, /*rolled_back=*/false).kind == FirmwareChangeKind::NONE);
  }
  CHECK_EQ(dev.store.writes, 3);  // first install, update, rollback: nothing else touched flash
}

TEST_CASE(test_revert_is_reported_once_then_none) {
  SimDevice dev;
  const FirmwareIdentity a = fw("mitsubishi", "0.1.0", "aaaaaaa");
  const FirmwareIdentity b = fw("mitsubishi", "0.2.0", "bbbbbbb");
  dev.boot(a, nullptr);
  dev.boot(b, &a);
  const FirmwareChange revert = dev.boot(a, &b, false, /*revert=*/true);
  CHECK(revert.kind == FirmwareChangeKind::REVERT);
  CHECK_EQ(std::string(revert.from.version), "0.2.0");
  CHECK(dev.boot(a, &b).kind == FirmwareChangeKind::NONE);
}

TEST_CASE(test_accept_rollback_signal_table) {
  // rtc_pending, image_is_new, other_slot_failed -> accepted
  CHECK(accept_rollback_signal(true, false, false));    // a failed trial left the RTC alert: always news
  CHECK(accept_rollback_signal(true, true, true));
  CHECK(accept_rollback_signal(false, true, true));     // new image + otadata shows a failed other slot
  CHECK_FALSE(accept_rollback_signal(false, false, true));  // the persistent state alone, image already handled
  CHECK_FALSE(accept_rollback_signal(false, true, false));
  CHECK_FALSE(accept_rollback_signal(false, false, false));
}

TEST_CASE(test_rollback_alert_is_not_reraised_after_acknowledgement) {
  test::reset_test_rtc();
  const uint32_t token_good = 0x1000u;
  const uint32_t token_bad = 0x2000u;
  {
    SystemLifecycle baseline;
    baseline.init(token_good);
    baseline.poll_runtime(35000, true);
    OtaSlotManager::arm_trial_rollback(0x00010000u);  // an OTA of the bad image was flashed
  }
  SystemLifecycle trial;
  trial.init(token_bad);
  BootQualificationMetrics starved{};  // the trial image fails a critical gate and condemns itself (RTC alert)
  starved.uptime_ms = ota_constants::PROBATION_MS;
  starved.ota_component_ready = true;
  starved.wifi_component_ready = true;
  CHECK(is_critical_qualification_failure(OtaSlotManager::process_trial_qualification(starved)));

  // The bootloader runs the good image again: the RTC alert is pending, so the rollback is reported once.
  SystemLifecycle after_rollback;
  after_rollback.init(token_good, /*image_is_new=*/true);
  CHECK(after_rollback.get_state() == LifecycleState::ROLLBACK_TRIGGERED);
  OtaSlotManager::acknowledge_rollback_alert();  // delivered to Home Assistant

  // Following boots (the history has handled this image): no ROLLBACK_TRIGGERED, no rollback flag.
  for (int i = 0; i < 3; i++) {
    SystemLifecycle later;
    later.init(token_good, /*image_is_new=*/false);
    CHECK_FALSE(later.is_ota_rolled_back());
    CHECK(later.get_state() == LifecycleState::COMMITTED_STABLE);
    later.poll_runtime(35000, true);  // a healthy boot clears the unstable-reboot counter
  }
  test::reset_test_rtc();
}

// ------------------------------------------------------------------------------
// The other slot: one inspection becomes one plain info value
// ------------------------------------------------------------------------------

namespace {

SlotInspectionResult inspection_of_mitsubishi_image() {
  SlotInspectionResult r;
  r.inactive_slot = "ota_1";
  r.is_valid = true;
  r.is_safe_to_boot = true;
  r.found_brand = "mitsubishi";
  r.desc_version = "0.1.0-alpha.6";
  r.desc_commit = "c71e371";
  r.short_sha = "0123456789abcdef";
  r.desc_build_time = 1795900000u;
  r.is_official = true;
  return r;
}

int g_inspections = 0;
SlotInspectionResult counting_inspector() {
  g_inspections++;
  return inspection_of_mitsubishi_image();
}

}  // namespace

TEST_CASE(test_other_slot_info_from_inspection_table) {
  const OtherSlotInfo ok = other_slot_info_from_inspection(inspection_of_mitsubishi_image(), "ota_0");
  CHECK_EQ(std::string(ok.slot), "ota_1");
  CHECK(ok.status == OtherSlotStatus::BOOTABLE);
  CHECK(ok.has_image);
  CHECK(ok.official);
  CHECK_EQ(std::string(ok.image.brand), "mitsubishi");
  CHECK_EQ(std::string(ok.image.version), "0.1.0-alpha.6");
  CHECK_EQ(std::string(ok.image.commit), "c71e371");
  CHECK_EQ(ok.image.build_time, 1795900000u);
  CHECK_EQ(std::string(ok.image.sha), "0123456789abcdef");

  // An inspection without a readable SHA ("N/A" default) leaves it unknown instead of inventing one.
  SlotInspectionResult no_sha = inspection_of_mitsubishi_image();
  no_sha.short_sha = "N/A";
  CHECK_FALSE(other_slot_info_from_inspection(no_sha, "ota_0").image.has_sha());

  SlotInspectionResult empty;
  empty.is_empty = true;
  const OtherSlotInfo e = other_slot_info_from_inspection(empty, "ota_1");
  CHECK(e.status == OtherSlotStatus::EMPTY);
  CHECK_FALSE(e.has_image);
  CHECK_EQ(std::string(e.slot), "ota_0");  // falls back to the label derived from the running slot

  SlotInspectionResult condemned;
  condemned.is_condemned = true;
  CHECK(other_slot_info_from_inspection(condemned, "ota_0").status == OtherSlotStatus::CONDEMNED);

  SlotInspectionResult foreign;  // verified image without an OpenHVAC descriptor
  foreign.inactive_slot = "ota_1";
  foreign.is_valid = true;
  foreign.reject_code = "no_descriptor";
  const OtherSlotInfo f = other_slot_info_from_inspection(foreign, "ota_0");
  CHECK(f.status == OtherSlotStatus::INVALID);
  CHECK_FALSE(f.has_image);

  const OtherSlotInfo pending = other_slot_info_pending("ota_1");
  CHECK(pending.status == OtherSlotStatus::PENDING);
  CHECK_EQ(std::string(pending.slot), "ota_0");
  CHECK_EQ(std::string(other_slot_label("weird")), "?");
  CHECK_EQ(std::string(other_slot_status_str(OtherSlotStatus::CONDEMNED)), "condemned");
}

TEST_CASE(test_banner_summaries) {
  char buf[96];
  FirmwareChange c;
  format_firmware_change_summary(c, buf, sizeof(buf));
  CHECK_EQ(std::string(buf), "none");

  c.kind = FirmwareChangeKind::FIRST_INSTALL;
  format_firmware_change_summary(c, buf, sizeof(buf));
  CHECK_EQ(std::string(buf), "first install");

  const FirmwareIdentity his = fw("hisense", "0.1.0-alpha.5", "abc1234");
  c = change_from(his, fw("hisense", "0.1.0-alpha.6", "bbbbbbb"));
  format_firmware_change_summary(c, buf, sizeof(buf));
  CHECK_EQ(std::string(buf), "update from hisense 0.1.0-alpha.5 (abc1234) [" + std::string(his.sha).substr(0, 8) + "]");

  const FirmwareIdentity dev = fw("mitsubishi", "0.1.0-alpha.6", "c5601c3-dirty", 0, "cab92a4b99999999");
  c = change_from(dev, fw("mitsubishi", "0.1.0-alpha.6", "c5601c3-dirty", 0, "50b7150d00000000"));
  format_firmware_change_summary(c, buf, sizeof(buf));
  CHECK_EQ(std::string(buf), "rebuild from mitsubishi 0.1.0-alpha.6 (c5601c3-dirty) [cab92a4b]");

  format_other_slot_summary(other_slot_info_from_inspection(inspection_of_mitsubishi_image(), "ota_0"), buf, sizeof(buf));
  CHECK_EQ(std::string(buf), "ota_1 bootable mitsubishi 0.1.0-alpha.6 (c71e371) [01234567]");
  format_other_slot_summary(other_slot_info_pending("ota_0"), buf, sizeof(buf));
  CHECK_EQ(std::string(buf), "ota_1 inspection pending");
}

TEST_CASE(test_slot_swap_target_shows_openhvac_identity_not_esphome_version) {
  char buf[96];
  // The inspection also carries the ESPHome/IDF version ("2026.10.2") and an empty date: neither may appear.
  SlotInspectionResult r = inspection_of_mitsubishi_image();
  r.version = "2026.10.2";
  r.compile_date = "";
  format_slot_image_identity(other_slot_info_from_inspection(r, "ota_0"), buf, sizeof(buf));
  CHECK_EQ(std::string(buf), "ota_1 mitsubishi 0.1.0-alpha.6 (c71e371) [01234567]");
  CHECK(std::string(buf).find("2026.10.2") == std::string::npos);

  // No OpenHVAC descriptor read: slot name and "unknown image".
  SlotInspectionResult none;
  none.inactive_slot = "ota_1";
  format_slot_image_identity(other_slot_info_from_inspection(none, "ota_0"), buf, sizeof(buf));
  CHECK_EQ(std::string(buf), "ota_1 unknown image");

  // Bounded: a tiny buffer is truncated and NUL-terminated.
  char tiny[8];
  format_slot_image_identity(other_slot_info_from_inspection(r, "ota_0"), tiny, sizeof(tiny));
  CHECK_EQ(std::string(tiny), "ota_1 m");
}

TEST_CASE(test_other_slot_is_inspected_once_per_boot) {
  g_inspections = 0;
  OtaSlotManager ota;
  ota.set_slot_inspector(&counting_inspector);

  // Before any inspection the info says "pending" and costs nothing.
  CHECK_FALSE(ota.is_other_slot_inspected());
  CHECK(ota.get_other_slot_info().status == OtherSlotStatus::PENDING);
  CHECK_EQ(g_inspections, 0);

  // The first caller pays; everyone after reads the kept result, however much time passes (F-09: no 10 s re-inspection).
  CHECK(ota.is_swap_ready());
  CHECK_EQ(g_inspections, 1);
  openhvac_test::advance_millis(60000);
  CHECK(ota.is_swap_ready());
  CHECK_EQ(ota.get_inactive_slot_name(), "ota_1");
  CHECK_EQ(ota.get_inactive_slot_version().empty(), false);
  CHECK_EQ(g_inspections, 1);
  CHECK(ota.is_other_slot_inspected());
  CHECK(ota.get_other_slot_info().status == OtherSlotStatus::BOOTABLE);

  // Only the OTA-completed guard looks again, because it inspects a slot that was just written.
  ota.inspect_inactive_slot_uncached();
  CHECK_EQ(g_inspections, 2);
  CHECK_EQ(ota.get_other_slot_info().image.brand[0], 'm');
}

TEST_CASE(test_other_slot_identity_shares_the_boots_headers_only_inspection) {
  g_inspections = 0;
  OtaSlotManager ota;
  ota.set_slot_inspector(&counting_inspector);

  // setup() inspects first (OpenHVACCore::inspect_other_slot) ...
  ota.inspect_inactive_slot();
  CHECK_EQ(g_inspections, 1);
  CHECK(ota.is_other_slot_inspected());
  CHECK_EQ(ota.other_slot_generation(), 1u);

  // ... and detect_firmware_change() then reads the identity from that kept result: no second flash read.
  FirmwareIdentity other;
  CHECK(ota.read_other_slot_identity(other));
  CHECK_EQ(std::string(other.version), "0.1.0-alpha.6");
  CHECK_EQ(std::string(other.sha), "0123456789abcdef");
  CHECK_EQ(g_inspections, 1);
  CHECK_EQ(ota.other_slot_generation(), 1u);  // one settled [OPENHVAC:SLOTS] line, not a second one
  // After setup the status is never pending.
  CHECK(ota.get_other_slot_info().status != OtherSlotStatus::PENDING);
}

TEST_CASE(test_other_slot_identity_first_caller_inspects_once) {
  g_inspections = 0;
  OtaSlotManager ota;
  ota.set_slot_inspector(&counting_inspector);
  FirmwareIdentity other;
  CHECK(ota.read_other_slot_identity(other));
  CHECK(ota.read_other_slot_identity(other));
  CHECK_EQ(g_inspections, 1);
  CHECK(ota.is_other_slot_inspected());
}

TEST_CASE(test_other_slot_identity_is_absent_for_empty_or_foreign_slots) {
  OtaSlotManager ota;
  ota.set_slot_inspector([]() {
    SlotInspectionResult r;
    r.is_empty = true;
    return r;
  });
  FirmwareIdentity other = fw("untouched", "1.0.0", "x");
  CHECK_FALSE(ota.read_other_slot_identity(other));
  CHECK_EQ(std::string(other.brand), "untouched");
}

// ------------------------------------------------------------------------------
// RTC hand-over notes (revert flag, rejected OTA)
// ------------------------------------------------------------------------------

TEST_CASE(test_revert_note_is_consumed_once_and_survives_image_change) {
  test::reset_test_rtc();
  CHECK_FALSE(OtaSlotManager::consume_manual_revert());

  OtaSlotManager::note_manual_revert();
  // The boot after the swap runs a different image: the lifecycle init treats it as a fresh image and must keep the note.
  SystemLifecycle next_boot;
  next_boot.init(0xABCD0001u);
  CHECK(OtaSlotManager::consume_manual_revert());
  CHECK_FALSE(OtaSlotManager::consume_manual_revert());  // only the first boot reports a revert
  test::reset_test_rtc();
}

TEST_CASE(test_rejection_note_is_consumed_once_and_survives_image_change) {
  test::reset_test_rtc();
  char reason[16];
  char brand[16];
  CHECK_FALSE(OtaSlotManager::consume_ota_rejection(reason, sizeof(reason), brand, sizeof(brand)));

  OtaSlotManager::note_ota_rejection("no_descriptor", "none");
  SystemLifecycle next_boot;
  next_boot.init(0xABCD0002u);
  CHECK(OtaSlotManager::consume_ota_rejection(reason, sizeof(reason), brand, sizeof(brand)));
  CHECK_EQ(std::string(reason), "no_descriptor");
  CHECK_EQ(std::string(brand), "none");
  CHECK_FALSE(OtaSlotManager::consume_ota_rejection(reason, sizeof(reason), brand, sizeof(brand)));
  test::reset_test_rtc();
}

TEST_CASE(test_notes_are_not_invented_on_a_cold_rtc) {
  test::reset_test_rtc();
  SystemLifecycle cold_boot;
  cold_boot.init(0xABCD0003u);
  char reason[16];
  char brand[16];
  CHECK_FALSE(OtaSlotManager::consume_manual_revert());
  CHECK_FALSE(OtaSlotManager::consume_ota_rejection(reason, sizeof(reason), brand, sizeof(brand)));
  test::reset_test_rtc();
}

// ------------------------------------------------------------------------------
// Telemetry subpath "history"
// ------------------------------------------------------------------------------

namespace {

PlatformSnapshot history_snapshot(const FirmwareChange &change, const OtherSlotInfo &other) {
  PlatformSnapshot snap;
  snap.history.last_change = change;
  snap.history.other_slot = other;
  return snap;
}

}  // namespace

TEST_CASE(test_history_telemetry_pending_and_no_change) {
  const PlatformSnapshot snap = history_snapshot(FirmwareChange{}, other_slot_info_pending("ota_0"));
  MockJsonObject json;
  TelemetryDispatcher::populate_response(json, snap, "history");
  CHECK_EQ(json.get("prev_slot"), "ota_1");
  CHECK_EQ(json.get("prev_status"), "pending");
  CHECK_EQ(json.get("last_change"), "none");
  // Conditional keys stay absent
  CHECK_FALSE(json.has("prev_brand"));
  CHECK_FALSE(json.has("prev_version"));
  CHECK_FALSE(json.has("prev_commit"));
  CHECK_FALSE(json.has("prev_sha"));
  CHECK_FALSE(json.has("changed_from_sha"));
  CHECK_FALSE(json.has("prev_built"));
  CHECK_FALSE(json.has("prev_official"));
  CHECK_FALSE(json.has("changed_from_brand"));
  CHECK_EQ(json.get("recipe_cleared"), "false");  // always present: did this boot's commit erase another brand's recipe
}

TEST_CASE(test_history_telemetry_brand_switch_full) {
  const FirmwareIdentity his = fw("hisense", "0.1.0-alpha.5", "abc1234");
  const FirmwareChange change = change_from(his, fw("mitsubishi", "0.1.0-alpha.6", "c71e371"));
  PlatformSnapshot snap =
      history_snapshot(change, other_slot_info_from_inspection(inspection_of_mitsubishi_image(), "ota_0"));
  snap.history.recipe_cleared = true;  // set by the commit-time erase, independent of the change kind
  MockJsonObject json;
  TelemetryDispatcher::populate_response(json, snap, "history");
  CHECK_EQ(json.get("prev_slot"), "ota_1");
  CHECK_EQ(json.get("prev_status"), "bootable");
  CHECK_EQ(json.get("prev_brand"), "mitsubishi");
  CHECK_EQ(json.get("prev_version"), "0.1.0-alpha.6");
  CHECK_EQ(json.get("prev_commit"), "c71e371");
  CHECK_EQ(json.get("prev_sha"), "0123456789abcdef");
  CHECK_EQ(json.get("prev_built"), "1795900000");
  CHECK_EQ(json.get("prev_official"), "true");
  CHECK_EQ(json.get("last_change"), "brand_switch");
  CHECK_EQ(json.get("changed_from_brand"), "hisense");
  CHECK_EQ(json.get("changed_from_version"), "0.1.0-alpha.5");
  CHECK_EQ(json.get("changed_from_commit"), "abc1234");
  CHECK_EQ(json.get("changed_from_sha"), std::string(his.sha));  // the other slot's SHA is always known
  CHECK_EQ(json.get("recipe_cleared"), "true");
}

TEST_CASE(test_history_telemetry_first_install_has_no_from) {
  FirmwareChange first;
  first.kind = FirmwareChangeKind::FIRST_INSTALL;
  MockJsonObject json;
  TelemetryDispatcher::populate_response(json, history_snapshot(first, other_slot_info_pending("ota_0")), "history");
  CHECK_EQ(json.get("last_change"), "first_install");
  CHECK_FALSE(json.has("changed_from_brand"));

  const FirmwareIdentity before = fw("mitsubishi", "0.1.0", "aaaaaaa");
  const FirmwareChange update = change_from(before, fw("mitsubishi", "0.1.1", "bbbbbbb"));
  MockJsonObject json2;
  TelemetryDispatcher::populate_response(json2, history_snapshot(update, other_slot_info_pending("ota_0")), "history");
  CHECK_EQ(json2.get("last_change"), "update");
  CHECK_EQ(json2.get("changed_from_version"), "0.1.0");
  CHECK_EQ(json2.get("recipe_cleared"), "false");
}

TEST_CASE(test_history_telemetry_worst_case_fits_the_512_byte_slice) {
  // Longest values in every field, serialized through the real bounded writer: must stay inside the budget.
  const FirmwareIdentity before = fw("abcdefghijklmno", "1234567890.1234567890.12", "0123456789abcde", 0, "fedcba9876543210");
  const FirmwareChange change = change_from(before, fw("zzzzzzzzzzzzzzz", "9.9.9", "fffffff"));
  OtherSlotInfo other = other_slot_info_from_inspection(inspection_of_mitsubishi_image(), "ota_0");
  other.image = fw("abcdefghijklmno", "1234567890.1234567890.12", "0123456789abcde", 4294967295u, "0123456789abcdef");

  MockJsonObject json;
  auto w = make_bounded_writer<512>(json, "history");
  PlatformSnapshot snap = history_snapshot(change, other);
  snap.history.recipe_cleared = true;
  HistoryTelemetrySlice::capture(snap).serialize(w);
  printf("[budget] history worst case = %zu bytes\n", w.estimated_bytes());
  CHECK_FALSE(w.is_overflowed());
  CHECK(json.has("recipe_cleared"));
  CHECK_EQ(json.get("prev_built"), "4294967295");
}

// ------------------------------------------------------------------------------
// Events: firmware_changed, ota_rejected re-send, latched events own their text
// ------------------------------------------------------------------------------

namespace {

using Captured = std::vector<std::map<std::string, std::string>>;

void capture_into(EventDispatcher &d, Captured &out) {
  d.set_event_sink([&out](const std::string &event, const std::map<std::string, std::string> &data) {
    CHECK_EQ(event, std::string(HA_OPENHVAC_EVENT_NAME));
    out.push_back(data);
  });
}

}  // namespace

TEST_CASE(test_firmware_changed_event_is_latched_until_api_connects_then_sent_once) {
  EventDispatcher d;
  Captured got;
  capture_into(d, got);

  const FirmwareIdentity his = fw("hisense", "0.1.0-alpha.5", "abc1234", 0, "cab92a4b00000000");
  const FirmwareChange change = change_from(his, fw("mitsubishi", "0.1.0-alpha.6", "c71e371"));
  d.dispatch_firmware_changed(build_firmware_changed_event(change, "ota_1"));

  CHECK(d.has_pending_firmware_changed());
  CHECK(d.has_pending_boot_alerts());
  CHECK_EQ(got.size(), 0u);  // offline: nothing sent yet

  d.on_client_connected();
  CHECK_EQ(got.size(), 1u);
  CHECK_FALSE(d.has_pending_firmware_changed());
  CHECK_EQ(got[0].at("event"), "firmware_changed");
  CHECK_EQ(got[0].at("kind"), "brand_switch");
  CHECK_EQ(got[0].at("from_brand"), "hisense");
  CHECK_EQ(got[0].at("from_version"), "0.1.0-alpha.5");
  CHECK_EQ(got[0].at("from_commit"), "abc1234");
  CHECK_EQ(got[0].at("slot"), "ota_1");
  CHECK_EQ(got[0].at("from_sha"), "cab92a4b00000000");
  CHECK_EQ(got[0].count("recipe_cleared"), 0u);  // recipe_cleared is its own event now
  // mac + event + 6 keys = 8: the worst case fits the default payload capacity.
  CHECK_EQ(got[0].size(), 8u);
  CHECK_EQ(EventPayloadCapacity<FirmwareChangedEvent>::value, 8u);
  CHECK_EQ(EventPayloadCapacity<OtaRejectedEvent>::value, 8u);

  d.on_client_connected();  // a second connection must not repeat it
  CHECK_EQ(got.size(), 1u);
}

TEST_CASE(test_firmware_changed_event_key_presence_rules) {
  EventDispatcher d;
  Captured got;
  capture_into(d, got);

  FirmwareChange first;
  first.kind = FirmwareChangeKind::FIRST_INSTALL;
  d.dispatch_firmware_changed(build_firmware_changed_event(first, "ota_0"));
  d.on_client_connected();
  CHECK_EQ(got[0].at("kind"), "first_install");
  CHECK_EQ(got[0].count("from_brand"), 0u);
  CHECK_EQ(got[0].count("from_version"), 0u);
  CHECK_EQ(got[0].count("from_commit"), 0u);
  CHECK_EQ(got[0].count("from_sha"), 0u);

  const FirmwareIdentity before = fw("mitsubishi", "0.1.0", "aaaaaaa");
  const FirmwareChange update = change_from(before, fw("mitsubishi", "0.2.0", "bbbbbbb"));
  d.dispatch_firmware_changed(build_firmware_changed_event(update, "ota_1"));
  d.on_client_connected();
  CHECK_EQ(got[1].at("kind"), "update");
  CHECK_EQ(got[1].at("from_version"), "0.1.0");
  CHECK_EQ(got[1].count("from_sha"), 1u);
}

TEST_CASE(test_firmware_changed_dispatches_immediately_when_api_already_connected) {
  EventDispatcher d;
  Captured got;
  capture_into(d, got);
  d.set_connection_predicate([]() { return true; });
  FirmwareChange first;
  first.kind = FirmwareChangeKind::FIRST_INSTALL;
  d.dispatch_firmware_changed(build_firmware_changed_event(first, "ota_0"));
  CHECK_EQ(got.size(), 1u);
  CHECK_FALSE(d.has_pending_firmware_changed());
}

TEST_CASE(test_recipe_cleared_event_is_latched_until_api_connects_then_sent_once) {
  EventDispatcher d;
  Captured got;
  capture_into(d, got);

  RecipeClearedEvent evt;
  evt.brand = "mitsubishi";
  evt.reason = "brand_switch";
  d.dispatch_recipe_cleared(evt);
  CHECK(d.has_pending_recipe_cleared());
  CHECK(d.has_pending_boot_alerts());
  CHECK_EQ(got.size(), 0u);

  d.on_client_connected();
  CHECK_EQ(got.size(), 1u);
  CHECK_FALSE(d.has_pending_recipe_cleared());
  CHECK_EQ(got[0].at("event"), "recipe_cleared");
  CHECK_EQ(got[0].at("brand"), "mitsubishi");
  CHECK_EQ(got[0].at("reason"), "brand_switch");
  CHECK_EQ(got[0].size(), 4u);  // mac, event, brand, reason
  d.on_client_connected();
  CHECK_EQ(got.size(), 1u);
}

TEST_CASE(test_recipe_cleared_dispatches_immediately_when_api_already_connected) {
  EventDispatcher d;
  Captured got;
  capture_into(d, got);
  d.set_connection_predicate([]() { return true; });
  d.dispatch_recipe_cleared(RecipeClearedEvent{});
  CHECK_EQ(got.size(), 1u);
  CHECK_EQ(got[0].at("reason"), "brand_switch");
  CHECK_FALSE(d.has_pending_recipe_cleared());
}

TEST_CASE(test_ota_rejected_live_says_after_reboot_false_and_replay_says_true) {
  EventDispatcher d;
  Captured got;
  capture_into(d, got);

  d.dispatch_ota_rejected({"invalid_image", "none", "mitsubishi"});  // live: immediate
  CHECK_EQ(got.size(), 1u);
  CHECK_EQ(got[0].at("after_reboot"), "false");

  OtaRejectedEvent replay{"invalid_image", "none", "mitsubishi"};
  d.dispatch_ota_rejected_after_reboot(replay);  // latched until HA connects
  CHECK(d.has_pending_ota_rejected());
  CHECK_EQ(got.size(), 1u);
  d.on_client_connected();
  CHECK_EQ(got.size(), 2u);
  CHECK_EQ(got[1].at("event"), "ota_rejected");
  CHECK_EQ(got[1].at("reason"), "invalid_image");
  CHECK_EQ(got[1].at("found_brand"), "none");
  CHECK_EQ(got[1].at("running_brand"), "mitsubishi");
  CHECK_EQ(got[1].at("after_reboot"), "true");
  d.on_client_connected();
  CHECK_EQ(got.size(), 2u);  // sent once
}

TEST_CASE(test_latched_events_own_their_text_after_the_source_is_gone) {
  EventDispatcher d;
  Captured got;
  capture_into(d, got);

  // Each event is built from a std::string that is overwritten before the connection arrives.
  {
    std::string version = "0.1.0-alpha.6";
    std::string slot = "ota_1";
    d.dispatch_trial_started({slot.c_str(), version.c_str(), 30, 1});
    version.assign(version.size(), '#');
    slot.assign(slot.size(), '#');
  }
  {
    std::string failed_ver = "0.1.0-alpha.10";
    OtaRollbackEvent rb{"ota_1", failed_ver.c_str(), "ota_0", "panic_crash", 2};
    d.dispatch_rollback(rb);
    failed_ver.assign(failed_ver.size(), '#');
  }
  {
    std::string reset_reason = "Software Crash (Panic)";
    d.dispatch_safe_recovery_entered({"ota_0", 3, reset_reason.c_str(), true});
    reset_reason.assign(reset_reason.size(), '#');
  }
  {
    std::string rev = "9.9";
    d.dispatch_profile_mismatch({"1.0", rev.c_str()});
    rev.assign(rev.size(), '#');
  }
  {
    std::string active = "ota_0";
    d.dispatch_stability_sealed({30000, active.c_str()});
    active.assign(active.size(), '#');
  }
  {
    std::string reason = "no_descriptor";
    std::string brand = "none";
    OtaRejectedEvent r;
    r.reason = reason.c_str();
    r.found_brand = brand.c_str();
    r.running_brand = "hisense";
    d.dispatch_ota_rejected_after_reboot(r);
    reason.assign(reason.size(), '#');
    brand.assign(brand.size(), '#');
  }
  {
    FirmwareChange c;
    c.kind = FirmwareChangeKind::UPDATE;
    c.has_from = true;
    std::string from_version = "0.1.0";
    copy_text(c.from.brand, sizeof(c.from.brand), "mitsubishi");
    copy_text(c.from.version, sizeof(c.from.version), from_version.c_str());
    d.dispatch_firmware_changed(build_firmware_changed_event(c, "ota_1"));
    from_version.assign(from_version.size(), '#');
  }

  {
    std::string brand = "mitsubishi";
    RecipeClearedEvent r;
    r.brand = brand.c_str();
    d.dispatch_recipe_cleared(r);
    brand.assign(brand.size(), '#');
  }

  d.on_client_connected();
  CHECK_EQ(got.size(), 8u);

  std::map<std::string, std::map<std::string, std::string>> by_event;
  for (const auto &m : got) {
    by_event[m.at("event")] = m;
  }
  CHECK_EQ(by_event.at("ota_trial_started").at("version"), "0.1.0-alpha.6");
  CHECK_EQ(by_event.at("ota_trial_started").at("slot"), "ota_1");
  CHECK_EQ(by_event.at("ota_rollback").at("failed_ver"), "0.1.0-alpha.10");
  CHECK_EQ(by_event.at("safe_recovery_entered").at("reset_reason"), "Software Crash (Panic)");
  CHECK_EQ(by_event.at("profile_mismatch").at("detected"), "9.9");
  CHECK_EQ(by_event.at("flash_stability_sealed").at("slot"), "ota_0");
  CHECK_EQ(by_event.at("ota_rejected").at("reason"), "no_descriptor");
  CHECK_EQ(by_event.at("ota_rejected").at("found_brand"), "none");
  CHECK_EQ(by_event.at("firmware_changed").at("from_version"), "0.1.0");
  CHECK_EQ(by_event.at("recipe_cleared").at("brand"), "mitsubishi");
}

TEST_CASE(test_event_text_is_truncated_not_overrun) {
  const std::string too_long(200, 'x');
  OtaTrialStartedEvent e{"ota_1", too_long.c_str(), 30, 1};
  CHECK_EQ(strlen(e.version.c_str()), 23u);  // FixedText<24>: 23 characters plus the terminator
}
