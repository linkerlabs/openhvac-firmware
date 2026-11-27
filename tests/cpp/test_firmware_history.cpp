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

FirmwareIdentity fw(const char *brand, const char *version, const char *commit, uint32_t built = 0,
                    const char *sha = nullptr) {
  return make_firmware_identity(brand, version, commit, built, sha);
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
  FirmwareHistoryRecord rec{};
  size_t stored_len{sizeof(FirmwareHistoryRecord)};  // HISTORY_RECORD_V1_LEN when a version-1 record is planted
  int writes{0};
  bool read(FirmwareHistoryRecord &out, size_t &len) override {
    if (!has) return false;
    memset(&out, 0, sizeof(out));
    memcpy(&out, &rec, stored_len);
    len = stored_len;
    return true;
  }
  bool write(const FirmwareHistoryRecord &in) override {
    rec = in;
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

struct ClassifyRow {
  const char *name;
  bool has_previous;
  FirmwareIdentity previous;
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
  return classify_firmware_change(r.has_previous ? &r.previous : nullptr, r.running, r.has_other ? &r.other : nullptr,
                                  r.rolled_back, r.manual_revert);
}

}  // namespace

TEST_CASE(test_classify_firmware_change_table) {
  const FirmwareIdentity his5 = fw("hisense", "0.1.0-alpha.5", "aaaaaaa");
  const FirmwareIdentity mit6 = fw("mitsubishi", "0.1.0-alpha.6", "bbbbbbb");
  const FirmwareIdentity mit10 = fw("mitsubishi", "0.1.0-alpha.10", "ccccccc");
  const FirmwareIdentity mit_rel = fw("mitsubishi", "0.1.0", "ddddddd");
  const FirmwareIdentity none{};

  const ClassifyRow rows[] = {
      // name                     prev?  previous running   other?  other  rb     rev    expected                              from?  from_version
      {"rule1 rollback",          true,  mit10,  mit6,      false,  none,  true,  false, FirmwareChangeKind::ROLLBACK,        true,  "0.1.0-alpha.10"},
      {"rule1 rollback no record", false, none,  mit6,      false,  none,  true,  false, FirmwareChangeKind::ROLLBACK,        false, ""},
      {"rule2 revert",            true,  his5,   mit6,      false,  none,  false, true,  FirmwareChangeKind::REVERT,          true,  "0.1.0-alpha.5"},
      {"rule3 first install",     false, none,   mit6,      false,  none,  false, false, FirmwareChangeKind::FIRST_INSTALL,   false, ""},
      {"rule3 empty other slot",  false, none,   mit6,      true,   none,  false, false, FirmwareChangeKind::FIRST_INSTALL,   false, ""},
      {"rule3 other slot update", false, none,   mit10,     true,   mit6,  false, false, FirmwareChangeKind::UPDATE,          true,  "0.1.0-alpha.6"},
      {"rule3 other slot brand",  false, none,   mit6,      true,   his5,  false, false, FirmwareChangeKind::BRAND_SWITCH,    true,  "0.1.0-alpha.5"},
      {"rule3 other slot same",   false, none,   mit6,      true,   mit6,  false, false, FirmwareChangeKind::NONE,            false, ""},
      {"rule4 brand switch",      true,  his5,   mit6,      false,  none,  false, false, FirmwareChangeKind::BRAND_SWITCH,    true,  "0.1.0-alpha.5"},
      {"rule5 update",            true,  mit6,   mit10,     false,  none,  false, false, FirmwareChangeKind::UPDATE,          true,  "0.1.0-alpha.6"},
      {"rule5 update to release", true,  mit10,  mit_rel,   false,  none,  false, false, FirmwareChangeKind::UPDATE,          true,  "0.1.0-alpha.10"},
      {"rule5 downgrade",         true,  mit10,  mit6,      false,  none,  false, false, FirmwareChangeKind::DOWNGRADE,       true,  "0.1.0-alpha.10"},
      {"rule5 downgrade release", true,  mit_rel, mit10,    false,  none,  false, false, FirmwareChangeKind::DOWNGRADE,       true,  "0.1.0"},
      {"rule6 rebuild",           true,  mit6,   fw("mitsubishi", "0.1.0-alpha.6", "eeeeeee"), false, none, false, false,
                                                                                    FirmwareChangeKind::REBUILD,        true,  "0.1.0-alpha.6"},
      {"rule6 unparsable version", true, fw("mitsubishi", "dev", "1111111"), fw("mitsubishi", "dev", "2222222"), false, none, false, false,
                                                                                    FirmwareChangeKind::REBUILD,        true,  "dev"},
      {"rule6 same commit, other SHA", true, fw("mitsubishi", "0.1.0-alpha.6", "c5601c3-dirty", 0, "cab92a4b00000000"),
                                          fw("mitsubishi", "0.1.0-alpha.6", "c5601c3-dirty", 0, "50b7150d00000000"), false, none, false, false,
                                                                                    FirmwareChangeKind::REBUILD,        true,  "0.1.0-alpha.6"},
      {"rule6 other-slot fallback, other SHA", false, none, fw("mitsubishi", "0.1.0-alpha.6", "c5601c3-dirty", 0, "50b7150d00000000"),
                                          true, fw("mitsubishi", "0.1.0-alpha.6", "c5601c3-dirty", 0, "cab92a4b00000000"), false, false,
                                                                                    FirmwareChangeKind::REBUILD,        true,  "0.1.0-alpha.6"},
      {"rule7 same incl. SHA",    true,  fw("mitsubishi", "0.1.0-alpha.6", "c5601c3-dirty", 0, "cab92a4b00000000"),
                                         fw("mitsubishi", "0.1.0-alpha.6", "c5601c3-dirty", 0, "cab92a4b00000000"), false, none, false, false,
                                                                                    FirmwareChangeKind::NONE,           false, ""},
      {"rule7 previous SHA unknown (v1 record)", true, fw("mitsubishi", "0.1.0-alpha.6", "c5601c3-dirty"),
                                         fw("mitsubishi", "0.1.0-alpha.6", "c5601c3-dirty", 0, "50b7150d00000000"), false, none, false, false,
                                                                                    FirmwareChangeKind::NONE,           false, ""},
      {"rule7 running SHA unknown", true, fw("mitsubishi", "0.1.0-alpha.6", "c5601c3-dirty", 0, "50b7150d00000000"),
                                         fw("mitsubishi", "0.1.0-alpha.6", "c5601c3-dirty"), false, none, false, false,
                                                                                    FirmwareChangeKind::NONE,           false, ""},
      {"rule5 beats SHA",         true,  fw("mitsubishi", "0.1.0-alpha.6", "x", 0, "1111111111111111"),
                                         fw("mitsubishi", "0.1.0-alpha.10", "x", 0, "2222222222222222"), false, none, false, false,
                                                                                    FirmwareChangeKind::UPDATE,         true,  "0.1.0-alpha.6"},
      {"rule7 identical",         true,  mit6,   mit6,      false,  none,  false, false, FirmwareChangeKind::NONE,            false, ""},
      {"rule7 unparsable same",   true,  fw("mitsubishi", "dev", "1111111"), fw("mitsubishi", "dev", "1111111"), false, none, false, false,
                                                                                    FirmwareChangeKind::NONE,           false, ""},
      // Precedence collisions: the earlier rule must win.
      {"rollback beats brand",    true,  his5,   mit6,      false,  none,  true,  false, FirmwareChangeKind::ROLLBACK,        true,  "0.1.0-alpha.5"},
      {"rollback beats revert",   true,  mit10,  mit6,      false,  none,  true,  true,  FirmwareChangeKind::ROLLBACK,        true,  "0.1.0-alpha.10"},
      {"revert beats brand",      true,  his5,   mit6,      false,  none,  false, true,  FirmwareChangeKind::REVERT,          true,  "0.1.0-alpha.5"},
      {"revert beats first install", false, none, mit6,     false,  none,  false, true,  FirmwareChangeKind::REVERT,          false, ""},
      {"brand beats version",     true,  fw("hisense", "9.9.9", "aaaaaaa"), mit6, false, none, false, false,
                                                                                    FirmwareChangeKind::BRAND_SWITCH,   true,  "9.9.9"},
      {"previous beats other slot", true, mit6,  mit10,     true,   his5,  false, false, FirmwareChangeKind::UPDATE,          true,  "0.1.0-alpha.6"},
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
    }
    CHECK_FALSE(c.recipe_cleared);  // set by the caller on BRAND_SWITCH, never by the classifier
  }
}

TEST_CASE(test_classify_brand_comparison_is_normalized) {
  // "openhvac-daikin" and "Daikin" are the same brand: no false brand switch.
  const FirmwareIdentity before = fw("openhvac-daikin", "0.1.0", "aaaaaaa");
  const FirmwareIdentity running = fw("Daikin", "0.1.1", "bbbbbbb");
  CHECK(classify_firmware_change(&before, running, nullptr, false, false).kind == FirmwareChangeKind::UPDATE);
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
// NVS record
// ------------------------------------------------------------------------------

TEST_CASE(test_crc32_known_vector) {
  const char *text = "123456789";
  CHECK_EQ(crc32_ieee(reinterpret_cast<const uint8_t *>(text), 9), 0xCBF43926u);
}

TEST_CASE(test_history_record_roundtrip) {
  const FirmwareIdentity in = fw("mitsubishi", "0.1.0-alpha.6", "c71e371-dirty", 1795900000u);
  const FirmwareHistoryRecord rec = serialize_history_record(in);
  const uint8_t magic = rec.magic;  // copies: a packed field cannot bind to a reference
  const uint8_t ver = rec.record_ver;
  CHECK_EQ(magic, HISTORY_RECORD_MAGIC);
  CHECK_EQ(ver, HISTORY_RECORD_VER);

  FirmwareIdentity out;
  CHECK(deserialize_history_record(rec, sizeof(rec), out));
  CHECK_EQ(std::string(out.brand), "mitsubishi");
  CHECK_EQ(std::string(out.version), "0.1.0-alpha.6");
  CHECK_EQ(std::string(out.commit), "c71e371-dirty");
  CHECK_EQ(out.build_time, 1795900000u);
}

TEST_CASE(test_history_record_rejects_damage) {
  const FirmwareHistoryRecord good = serialize_history_record(fw("hisense", "0.1.0", "abc1234", 5));
  FirmwareIdentity out = fw("untouched", "1.0.0", "x");

  CHECK_FALSE(deserialize_history_record(good, sizeof(good) - 1, out));  // wrong length
  CHECK_FALSE(deserialize_history_record(good, 0, out));

  FirmwareHistoryRecord bad = good;
  bad.magic = 0;
  CHECK_FALSE(deserialize_history_record(bad, sizeof(bad), out));

  bad = good;
  bad.record_ver = 3;  // future record layout
  CHECK_FALSE(deserialize_history_record(bad, sizeof(bad), out));

  bad = good;
  bad.version[3] ^= 0x01;  // one flipped bit: CRC must catch it
  CHECK_FALSE(deserialize_history_record(bad, sizeof(bad), out));

  bad = good;
  bad.build_time ^= 1u;
  CHECK_FALSE(deserialize_history_record(bad, sizeof(bad), out));

  CHECK_EQ(std::string(out.brand), "untouched");  // a failed read never writes the output
}

TEST_CASE(test_history_record_v2_carries_the_build_sha) {
  const FirmwareIdentity in = fw("mitsubishi", "0.1.0-alpha.6", "c5601c3-dirty", 1, "cab92a4b12345678");
  const FirmwareHistoryRecord rec = serialize_history_record(in);
  FirmwareIdentity out;
  CHECK(deserialize_history_record(rec, sizeof(rec), out));
  CHECK_EQ(std::string(out.sha), "cab92a4b12345678");
  CHECK(out.has_sha());
}

TEST_CASE(test_history_record_v1_still_loads_with_unknown_sha) {
  // Build a version-1 record exactly as the previous firmware wrote it (66 bytes, no SHA).
  FirmwareHistoryRecordV1 v1;
  memset(&v1, 0, sizeof(v1));
  v1.magic = HISTORY_RECORD_MAGIC;
  v1.record_ver = 1;
  snprintf(v1.brand, sizeof(v1.brand), "mitsubishi");
  snprintf(v1.version, sizeof(v1.version), "0.1.0-alpha.6");
  snprintf(v1.commit, sizeof(v1.commit), "c5601c3-dirty");
  v1.build_time = 1795900000u;
  v1.crc = crc32_ieee(reinterpret_cast<const uint8_t *>(&v1), sizeof(v1) - sizeof(v1.crc));

  FirmwareHistoryRecord holder;
  memset(&holder, 0, sizeof(holder));
  memcpy(&holder, &v1, sizeof(v1));

  FirmwareIdentity out;
  CHECK(deserialize_history_record(holder, HISTORY_RECORD_V1_LEN, out));
  CHECK_EQ(std::string(out.brand), "mitsubishi");
  CHECK_EQ(std::string(out.commit), "c5601c3-dirty");
  CHECK_EQ(out.build_time, 1795900000u);
  CHECK_FALSE(out.has_sha());

  // A damaged v1 record is still rejected, and a v1 length with a v2 version byte is not a valid record.
  FirmwareHistoryRecord damaged = holder;
  damaged.version[2] ^= 0x01;
  CHECK_FALSE(deserialize_history_record(damaged, HISTORY_RECORD_V1_LEN, out));
  FirmwareHistoryRecord wrong_ver = holder;
  wrong_ver.record_ver = 2;
  CHECK_FALSE(deserialize_history_record(wrong_ver, HISTORY_RECORD_V1_LEN, out));
}

TEST_CASE(test_history_v1_record_loads_through_the_store_and_is_upgraded_once) {
  MemHistoryStore store;
  FirmwareHistoryRecordV1 v1;
  memset(&v1, 0, sizeof(v1));
  v1.magic = HISTORY_RECORD_MAGIC;
  v1.record_ver = 1;
  snprintf(v1.brand, sizeof(v1.brand), "mitsubishi");
  snprintf(v1.version, sizeof(v1.version), "0.1.0-alpha.6");
  snprintf(v1.commit, sizeof(v1.commit), "c5601c3-dirty");
  v1.crc = crc32_ieee(reinterpret_cast<const uint8_t *>(&v1), sizeof(v1) - sizeof(v1.crc));
  memcpy(&store.rec, &v1, sizeof(v1));
  store.stored_len = HISTORY_RECORD_V1_LEN;
  store.has = true;

  FirmwareHistory history;
  history.set_store(&store);
  FirmwareIdentity previous;
  CHECK(history.load_previous(previous));
  CHECK_FALSE(previous.has_sha());

  // Same commit: classified as no change, but the record is rewritten once so it gains the SHA.
  const FirmwareIdentity running = fw("mitsubishi", "0.1.0-alpha.6", "c5601c3-dirty", 5, "50b7150d00000000");
  CHECK(classify_firmware_change(&previous, running, nullptr, false, false).kind == FirmwareChangeKind::NONE);
  store.stored_len = sizeof(FirmwareHistoryRecord);
  CHECK(history.remember_running(running, &previous));
  CHECK_EQ(store.writes, 1);
  CHECK(history.load_previous(previous));
  CHECK_EQ(std::string(previous.sha), "50b7150d00000000");
  CHECK_FALSE(history.remember_running(running, &previous));  // steady state: no more writes
  CHECK_EQ(store.writes, 1);

  // The next desk build (same commit, different SHA) is a rebuild and is remembered.
  const FirmwareIdentity next = fw("mitsubishi", "0.1.0-alpha.6", "c5601c3-dirty", 6, "cab92a4b00000000");
  CHECK(classify_firmware_change(&previous, next, nullptr, false, false).kind == FirmwareChangeKind::REBUILD);
  CHECK(history.remember_running(next, &previous));
  CHECK_EQ(store.writes, 2);
}

TEST_CASE(test_history_record_unterminated_strings_are_bounded) {
  FirmwareHistoryRecord rec = serialize_history_record(fw("a", "b", "c"));
  memset(rec.brand, 'x', sizeof(rec.brand));  // no NUL anywhere in the field
  rec.crc = crc32_ieee(reinterpret_cast<const uint8_t *>(&rec), sizeof(rec) - sizeof(rec.crc));
  FirmwareIdentity out;
  CHECK(deserialize_history_record(rec, sizeof(rec), out));
  CHECK_EQ(strlen(out.brand), FW_BRAND_LEN - 1);
}

TEST_CASE(test_identity_copy_truncates_and_terminates) {
  const FirmwareIdentity id = fw("a-very-long-brand-name-here", "1", "2");
  CHECK_EQ(strlen(id.brand), FW_BRAND_LEN - 1);
  CHECK_EQ(id.brand[FW_BRAND_LEN - 1], '\0');
  const FirmwareIdentity empty = fw(nullptr, nullptr, nullptr);
  CHECK(empty.is_empty());
}

TEST_CASE(test_history_writes_only_when_firmware_differs) {
  MemHistoryStore store;
  FirmwareHistory history;
  history.set_store(&store);
  const FirmwareIdentity v6 = fw("mitsubishi", "0.1.0-alpha.6", "bbbbbbb", 100);

  // Fresh device: no record, so the first boot writes it
  FirmwareIdentity previous;
  CHECK_FALSE(history.load_previous(previous));
  CHECK(history.remember_running(v6, nullptr));
  CHECK_EQ(store.writes, 1);

  // Normal reboot of the same image: loaded record matches, flash untouched (even if build_time differs)
  CHECK(history.load_previous(previous));
  CHECK(is_same_firmware(previous, v6));
  CHECK_FALSE(history.remember_running(fw("mitsubishi", "0.1.0-alpha.6", "bbbbbbb", 999), &previous));
  CHECK_EQ(store.writes, 1);

  // New commit: written once
  CHECK(history.remember_running(fw("mitsubishi", "0.1.0-alpha.6", "ccccccc", 200), &previous));
  CHECK_EQ(store.writes, 2);
  CHECK(history.load_previous(previous));
  CHECK_EQ(std::string(previous.commit), "ccccccc");
}

TEST_CASE(test_history_corrupt_record_counts_as_no_record) {
  MemHistoryStore store;
  FirmwareHistory history;
  history.set_store(&store);
  store.rec = serialize_history_record(fw("hisense", "0.1.0", "abc"));
  store.rec.crc ^= 0xFFu;
  store.has = true;
  FirmwareIdentity previous;
  CHECK_FALSE(history.load_previous(previous));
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
  c = classify_firmware_change(&his, fw("hisense", "0.1.0-alpha.6", "bbbbbbb"), nullptr, false, false);
  format_firmware_change_summary(c, buf, sizeof(buf));
  CHECK_EQ(std::string(buf), "update from hisense 0.1.0-alpha.5 (abc1234) [?]");

  const FirmwareIdentity dev = fw("mitsubishi", "0.1.0-alpha.6", "c5601c3-dirty", 0, "cab92a4b99999999");
  c = classify_firmware_change(&dev, fw("mitsubishi", "0.1.0-alpha.6", "c5601c3-dirty", 0, "50b7150d00000000"), nullptr,
                               false, false);
  format_firmware_change_summary(c, buf, sizeof(buf));
  CHECK_EQ(std::string(buf), "rebuild from mitsubishi 0.1.0-alpha.6 (c5601c3-dirty) [cab92a4b]");

  format_other_slot_summary(other_slot_info_from_inspection(inspection_of_mitsubishi_image(), "ota_0"), buf, sizeof(buf));
  CHECK_EQ(std::string(buf), "ota_1 bootable mitsubishi 0.1.0-alpha.6 (c71e371) [01234567]");
  format_other_slot_summary(other_slot_info_pending("ota_0"), buf, sizeof(buf));
  CHECK_EQ(std::string(buf), "ota_1 pending");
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

TEST_CASE(test_other_slot_identity_for_the_no_history_case) {
  g_inspections = 0;
  OtaSlotManager ota;
  ota.set_slot_inspector(&counting_inspector);
  FirmwareIdentity other;
  CHECK(ota.read_other_slot_identity(other));  // inspects now because it is still pending
  CHECK_EQ(std::string(other.version), "0.1.0-alpha.6");
  CHECK_EQ(g_inspections, 1);
  CHECK(ota.read_other_slot_identity(other));
  CHECK_EQ(g_inspections, 1);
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
  CHECK_FALSE(json.has("recipe_cleared"));
}

TEST_CASE(test_history_telemetry_brand_switch_full) {
  const FirmwareIdentity his = fw("hisense", "0.1.0-alpha.5", "abc1234");
  FirmwareChange change = classify_firmware_change(&his, fw("mitsubishi", "0.1.0-alpha.6", "c71e371"), nullptr, false, false);
  change.recipe_cleared = true;
  const PlatformSnapshot snap =
      history_snapshot(change, other_slot_info_from_inspection(inspection_of_mitsubishi_image(), "ota_0"));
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
  CHECK_EQ(json.get("changed_from_sha"), "");  // the previous firmware's SHA is unknown (v1 record)
  CHECK_EQ(json.get("recipe_cleared"), "true");
}

TEST_CASE(test_history_telemetry_first_install_has_no_from_and_update_has_no_recipe_flag) {
  FirmwareChange first;
  first.kind = FirmwareChangeKind::FIRST_INSTALL;
  MockJsonObject json;
  TelemetryDispatcher::populate_response(json, history_snapshot(first, other_slot_info_pending("ota_0")), "history");
  CHECK_EQ(json.get("last_change"), "first_install");
  CHECK_FALSE(json.has("changed_from_brand"));
  CHECK_FALSE(json.has("recipe_cleared"));

  const FirmwareIdentity before = fw("mitsubishi", "0.1.0", "aaaaaaa");
  const FirmwareChange update = classify_firmware_change(&before, fw("mitsubishi", "0.1.1", "bbbbbbb"), nullptr, false, false);
  MockJsonObject json2;
  TelemetryDispatcher::populate_response(json2, history_snapshot(update, other_slot_info_pending("ota_0")), "history");
  CHECK_EQ(json2.get("last_change"), "update");
  CHECK_EQ(json2.get("changed_from_version"), "0.1.0");
  CHECK_FALSE(json2.has("recipe_cleared"));
}

TEST_CASE(test_history_telemetry_worst_case_fits_the_512_byte_slice) {
  // Longest values in every field, serialized through the real bounded writer: must stay inside the budget.
  const FirmwareIdentity before = fw("abcdefghijklmno", "1234567890.1234567890.12", "0123456789abcde", 0, "fedcba9876543210");
  FirmwareChange change = classify_firmware_change(&before, fw("zzzzzzzzzzzzzzz", "9.9.9", "fffffff"), nullptr, false, false);
  change.recipe_cleared = true;
  OtherSlotInfo other = other_slot_info_from_inspection(inspection_of_mitsubishi_image(), "ota_0");
  other.image = fw("abcdefghijklmno", "1234567890.1234567890.12", "0123456789abcde", 4294967295u, "0123456789abcdef");

  MockJsonObject json;
  auto w = make_bounded_writer<512>(json, "history");
  HistoryTelemetrySlice::capture(history_snapshot(change, other)).serialize(w);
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
  FirmwareChange change = classify_firmware_change(&his, fw("mitsubishi", "0.1.0-alpha.6", "c71e371"), nullptr, false, false);
  change.recipe_cleared = true;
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
  CHECK_EQ(got[0].at("recipe_cleared"), "true");
  CHECK_EQ(got[0].at("from_sha"), "cab92a4b00000000");
  // mac + event + 7 keys = 9: the brand_switch worst case, which needs the per-event payload capacity of 9.
  CHECK_EQ(got[0].size(), 9u);
  CHECK_EQ(EventPayloadCapacity<FirmwareChangedEvent>::value, 9u);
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
  CHECK_EQ(got[0].count("recipe_cleared"), 0u);

  const FirmwareIdentity before = fw("mitsubishi", "0.1.0", "aaaaaaa");
  const FirmwareChange update = classify_firmware_change(&before, fw("mitsubishi", "0.2.0", "bbbbbbb"), nullptr, false, false);
  d.dispatch_firmware_changed(build_firmware_changed_event(update, "ota_1"));
  d.on_client_connected();
  CHECK_EQ(got[1].at("kind"), "update");
  CHECK_EQ(got[1].at("from_version"), "0.1.0");
  CHECK_EQ(got[1].count("from_sha"), 1u);
  CHECK_EQ(got[1].count("recipe_cleared"), 0u);  // recipe_cleared is for brand_switch only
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

  d.on_client_connected();
  CHECK_EQ(got.size(), 7u);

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
}

TEST_CASE(test_event_text_is_truncated_not_overrun) {
  const std::string too_long(200, 'x');
  OtaTrialStartedEvent e{"ota_1", too_long.c_str(), 30, 1};
  CHECK_EQ(strlen(e.version.c_str()), 23u);  // FixedText<24>: 23 characters plus the terminator
}
