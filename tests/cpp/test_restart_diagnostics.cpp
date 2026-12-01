// Restart diagnostics: the pure core (classification, record operations) and the facade over the RTC record. Characterizes the
// rules the bench relies on: how the previous boot's end is classified, that stages only advance, that nothing is written when
// nothing changes, and that the record is a separate 32-byte neighbour of the SystemRtcStore (whose layout is a contract).

#include "framework/test_framework.h"
#include "modules/lifecycle/restart_diagnostics.h"
#include "modules/lifecycle/system_rtc_store.h"
#include "esphome/core/hal.h"

#include <cstring>
#include <string>

using namespace esphome::openhvac_core;
using namespace esphome::openhvac_core::restart_diag;

namespace {

Record &rec() { return RtcStateStore::restart_diag_record(); }

void garbage() { std::memset(&rec(), 0xA5, sizeof(Record)); }
void wipe() { std::memset(&rec(), 0, sizeof(Record)); }

bool same(const Record &a, const Record &b) { return std::memcmp(&a, &b, sizeof(Record)) == 0; }

Record armed(uint8_t rom0 = 0x0C, uint8_t rom1 = 0x0C) {
  Record r;
  arm(r, rom0, rom1);
  return r;
}

}  // namespace

TEST_CASE(restart_diag_record_layout_and_neighbour_of_the_system_rtc_store) {
  CHECK_EQ(sizeof(Record), 32u);
  CHECK_EQ(RECORD_MAGIC, 0x4F524447u);
  CHECK_EQ(offsetof(Record, last_up_ms), 12u);
  CHECK_EQ(offsetof(Record, caller_pc), 16u);
  // The SystemRtcStore keeps its contract size and offset 0 of the shared block; the diagnostics record follows it.
  CHECK_EQ(sizeof(SystemRtcStore), 92u);
  const char *store = reinterpret_cast<const char *>(&RtcStateStore::testing_raw());
  const char *diag = reinterpret_cast<const char *>(&RtcStateStore::restart_diag_record());
  CHECK_EQ(static_cast<size_t>(diag - store), sizeof(SystemRtcStore));
}

TEST_CASE(restart_diag_names) {
  CHECK_EQ(std::string(stage_str(Stage::BOOT_ROM)), "boot_rom");
  CHECK_EQ(std::string(stage_str(Stage::BANNER_STARTED)), "banner_started");
  CHECK_EQ(std::string(stage_str(Stage::STABLE_30S)), "stable_30s");
  CHECK_EQ(std::string(stage_str(Stage::COUNT_)), "unknown");
  CHECK_EQ(std::string(cause_str(Cause::NONE)), "none");
  CHECK_EQ(std::string(cause_str(Cause::SLOT_SWAP)), "slot_swap");
  CHECK_EQ(std::string(cause_str(Cause::FACTORY_RESET)), "factory_reset");
  CHECK_EQ(std::string(cause_str(Cause::PROBATION_ROLLBACK)), "probation_rollback");
  CHECK_EQ(std::string(cause_str(Cause::SAFE_REBOOT)), "safe_reboot");
  CHECK_EQ(std::string(cause_str(Cause::REBOOT)), "reboot");
  CHECK_EQ(std::string(cause_str(Cause::ESP_RESTART_UNNAMED)), "esp_restart_unnamed");
  CHECK_EQ(std::string(ended_str(Ended::POWER)), "power");
  CHECK_EQ(std::string(ended_str(Ended::NO_RECORD)), "no_record");
  CHECK_EQ(std::string(ended_str(Ended::REQUESTED)), "requested");
  CHECK_EQ(std::string(ended_str(Ended::UNNAMED_RESTART)), "unnamed_restart");
  CHECK_EQ(std::string(ended_str(Ended::UNEXPLAINED)), "unexplained");
  CHECK_EQ(std::string(ended_str(Ended::CRASH)), "crash");
  CHECK_EQ(std::string(ended_str(Ended::OTHER)), "other");
  CHECK_EQ(std::string(rom_reset_name(0x0C)), "SW_CPU");
  CHECK_EQ(std::string(rom_reset_name(0x01)), "POWERON");
  CHECK_EQ(std::string(rom_reset_name(0x0F)), "BROWNOUT");
  CHECK_EQ(std::string(rom_reset_name(0x77)), "?");
  CHECK_EQ(std::string(rom_reset_name(0)), "?");
}

// ---------------------------------------------------------------------------
// Validity of the record
// ---------------------------------------------------------------------------

TEST_CASE(restart_diag_record_validity_rules) {
  Record r = armed();
  CHECK(record_valid(r));

  Record bad = r;
  bad.magic = 0x48564143;  // the SystemRtcStore magic is not ours
  CHECK_FALSE(record_valid(bad));

  bad = r;
  bad.version = RECORD_VERSION + 1;  // a future (or older) layout
  CHECK_FALSE(record_valid(bad));

  bad = r;
  bad.stage = static_cast<uint8_t>(Stage::COUNT_);
  CHECK_FALSE(record_valid(bad));

  bad = r;
  bad.cause = static_cast<uint8_t>(Cause::COUNT_);
  CHECK_FALSE(record_valid(bad));

  bad = r;
  bad.pc_count = 4;
  CHECK_FALSE(record_valid(bad));

  wipe();
  CHECK_FALSE(record_valid(rec()));
  garbage();
  CHECK_FALSE(record_valid(rec()));
}

// ---------------------------------------------------------------------------
// Classification table: every ended= class
// ---------------------------------------------------------------------------

TEST_CASE(restart_diag_classification_table) {
  // power-on wins over everything (the RTC is cleared by a real power-on; a surviving record says nothing)
  CHECK(classify_previous(false, Cause::NONE, ESP_RST_POWERON) == Ended::POWER);
  CHECK(classify_previous(true, Cause::SLOT_SWAP, ESP_RST_POWERON) == Ended::POWER);

  // no usable record, not a power-on
  CHECK(classify_previous(false, Cause::NONE, ESP_RST_SW) == Ended::NO_RECORD);
  CHECK(classify_previous(false, Cause::NONE, ESP_RST_DEEPSLEEP) == Ended::NO_RECORD);
  CHECK(classify_previous(false, Cause::NONE, ESP_RST_EXT) == Ended::NO_RECORD);

  // requested: every named cause with a software reset
  const Cause named[] = {Cause::SLOT_SWAP, Cause::FACTORY_RESET, Cause::PROBATION_ROLLBACK, Cause::SAFE_REBOOT, Cause::REBOOT};
  for (Cause c : named) {
    CHECK(is_named_cause(c));
    CHECK(classify_previous(true, c, ESP_RST_SW) == Ended::REQUESTED);
  }
  CHECK_FALSE(is_named_cause(Cause::NONE));
  CHECK_FALSE(is_named_cause(Cause::ESP_RESTART_UNNAMED));

  // unnamed restart and unexplained
  CHECK(classify_previous(true, Cause::ESP_RESTART_UNNAMED, ESP_RST_SW) == Ended::UNNAMED_RESTART);
  CHECK(classify_previous(true, Cause::NONE, ESP_RST_SW) == Ended::UNEXPLAINED);

  // crash class wins over a noted cause and works without a record
  const esp_reset_reason_t crashes[] = {ESP_RST_PANIC,      ESP_RST_INT_WDT, ESP_RST_TASK_WDT,
                                        ESP_RST_WDT,        ESP_RST_CPU_LOCKUP, ESP_RST_BROWNOUT};
  for (esp_reset_reason_t reason : crashes) {
    CHECK(is_crash_reason(reason));
    CHECK(classify_previous(true, Cause::NONE, reason) == Ended::CRASH);
    CHECK(classify_previous(true, Cause::SLOT_SWAP, reason) == Ended::CRASH);
    CHECK(classify_previous(false, Cause::NONE, reason) == Ended::CRASH);
  }

  // anything else with a valid record
  CHECK(classify_previous(true, Cause::NONE, ESP_RST_DEEPSLEEP) == Ended::OTHER);
  CHECK(classify_previous(true, Cause::NONE, ESP_RST_EXT) == Ended::OTHER);
  CHECK(classify_previous(true, Cause::SAFE_REBOOT, ESP_RST_UNKNOWN) == Ended::OTHER);

  // which classes the banner / a bench treats as abnormal
  CHECK(is_abnormal(Ended::UNNAMED_RESTART));
  CHECK(is_abnormal(Ended::UNEXPLAINED));
  CHECK(is_abnormal(Ended::CRASH));
  CHECK_FALSE(is_abnormal(Ended::POWER));
  CHECK_FALSE(is_abnormal(Ended::NO_RECORD));
  CHECK_FALSE(is_abnormal(Ended::REQUESTED));
  CHECK_FALSE(is_abnormal(Ended::OTHER));
}

// ---------------------------------------------------------------------------
// begin_boot: snapshot, classify, re-arm
// ---------------------------------------------------------------------------

TEST_CASE(restart_diag_begin_boot_garbage_record_is_not_trusted) {
  garbage();
  PrevBoot p = begin_boot_on(rec(), ESP_RST_SW, 0x0C, 0x0C);
  CHECK_FALSE(p.record_valid);
  CHECK(p.ended == Ended::NO_RECORD);
  CHECK_EQ(p.last_up_ms, 0u);
  CHECK_EQ(p.pc_count, 0u);
  CHECK_EQ(p.rom_rst[0], 0x0Cu);
  CHECK_EQ(p.esp_reason, static_cast<uint8_t>(ESP_RST_SW));
  CHECK(record_valid(rec()));  // re-armed

  garbage();
  p = begin_boot_on(rec(), ESP_RST_POWERON, 0x01, 0x01);
  CHECK(p.ended == Ended::POWER);
}

TEST_CASE(restart_diag_begin_boot_version_mismatch_is_not_trusted) {
  Record old = armed();
  old.version = 0;
  advance_stage(old, Stage::BANNER_STARTED, 100);  // refused: the record is not valid
  rec() = old;
  const PrevBoot p = begin_boot_on(rec(), ESP_RST_SW, 0x0C, 0x0C);
  CHECK_FALSE(p.record_valid);
  CHECK(p.ended == Ended::NO_RECORD);
  CHECK_EQ(rec().version, RECORD_VERSION);
}

TEST_CASE(restart_diag_begin_boot_snapshots_then_rearms) {
  Record r = armed(0x01, 0x01);
  CHECK(advance_stage(r, Stage::BANNER_STARTED, 2210));
  CHECK(note_cause(r, Cause::SLOT_SWAP, 2300));
  rec() = r;

  const PrevBoot p = begin_boot_on(rec(), ESP_RST_SW, 0x0C, 0x0C);
  CHECK(p.record_valid);
  CHECK(p.ended == Ended::REQUESTED);
  CHECK(p.cause == Cause::SLOT_SWAP);
  CHECK(p.stage == Stage::BANNER_STARTED);
  CHECK_EQ(p.last_up_ms, 2300u);
  CHECK_EQ(p.began_rom_rst[0], 0x01u);
  CHECK_EQ(p.rom_rst[0], 0x0Cu);

  // the live record belongs to the new boot now
  CHECK(record_valid(rec()));
  CHECK_EQ(rec().stage, static_cast<uint8_t>(Stage::BOOT_ROM));
  CHECK_EQ(rec().cause, static_cast<uint8_t>(Cause::NONE));
  CHECK_EQ(rec().last_up_ms, 0u);
  CHECK_EQ(rec().pc_count, 0u);
  CHECK_EQ(rec().rom_rst0, 0x0Cu);
  CHECK_EQ(rec().caller_pc[0], 0u);
}

TEST_CASE(restart_diag_begin_boot_carries_caller_pcs_only_up_to_the_count) {
  Record r = armed();
  const uint32_t pcs[2] = {0x400D1234u, 0x400D5678u};
  CHECK(note_unnamed_restart(r, pcs, 2));
  r.caller_pc[2] = 0xDEADBEEFu;  // beyond pc_count: must not leak into the snapshot
  rec() = r;
  const PrevBoot p = begin_boot_on(rec(), ESP_RST_SW, 0x0C, 0x0C);
  CHECK(p.ended == Ended::UNNAMED_RESTART);
  CHECK_EQ(p.pc_count, 2u);
  CHECK_EQ(p.caller_pc[0], 0x400D1234u);
  CHECK_EQ(p.caller_pc[1], 0x400D5678u);
  CHECK_EQ(p.caller_pc[2], 0u);
}

// ---------------------------------------------------------------------------
// Stages, causes, uptime: monotonic and no needless writes
// ---------------------------------------------------------------------------

TEST_CASE(restart_diag_stage_is_monotonic_and_writes_only_when_it_advances) {
  Record r = armed();
  CHECK(advance_stage(r, Stage::SETUP_BEGIN, 10));
  CHECK(advance_stage(r, Stage::BANNER_STARTED, 20));
  const Record before = r;
  CHECK_FALSE(advance_stage(r, Stage::BANNER_STARTED, 30));  // same stage
  CHECK_FALSE(advance_stage(r, Stage::RTC_READY, 40));       // backwards
  CHECK_FALSE(advance_stage(r, Stage::COUNT_, 50));          // out of range
  CHECK(same(r, before));                                    // nothing written, not even last_up_ms
  CHECK_EQ(r.last_up_ms, 20u);
  CHECK(advance_stage(r, Stage::TOKENS_DONE, 60));           // a skipped stage is fine, only the order matters
  CHECK_EQ(r.stage, static_cast<uint8_t>(Stage::TOKENS_DONE));
  CHECK_EQ(r.last_up_ms, 60u);
}

TEST_CASE(restart_diag_nothing_is_written_to_an_invalid_record) {
  garbage();
  Record before = rec();
  CHECK_FALSE(advance_stage(rec(), Stage::SETUP_BEGIN, 10));
  CHECK_FALSE(note_cause(rec(), Cause::SLOT_SWAP, 10));
  CHECK_FALSE(tick_uptime(rec(), 5000));
  const uint32_t pc = 0x400D0000u;
  CHECK_FALSE(note_unnamed_restart(rec(), &pc, 1));
  CHECK(same(rec(), before));
}

TEST_CASE(restart_diag_first_cause_wins) {
  Record r = armed();
  CHECK_FALSE(note_cause(r, Cause::NONE, 5));
  CHECK_FALSE(note_cause(r, Cause::COUNT_, 5));
  CHECK(note_cause(r, Cause::SLOT_SWAP, 100));
  const Record before = r;
  CHECK_FALSE(note_cause(r, Cause::SAFE_REBOOT, 200));  // ESPHome's hook runs after the swap named itself
  CHECK_FALSE(note_cause(r, Cause::SLOT_SWAP, 300));
  CHECK(same(r, before));
  CHECK_EQ(r.cause, static_cast<uint8_t>(Cause::SLOT_SWAP));
}

TEST_CASE(restart_diag_shutdown_handler_only_names_unannounced_restarts) {
  const uint32_t pcs[5] = {0x400D0001u, 0x400D0002u, 0x400D0003u, 0x400D0004u, 0x400D0005u};

  // announced restart: the handler adds nothing
  Record named = armed();
  CHECK(note_cause(named, Cause::FACTORY_RESET, 10));
  const Record before = named;
  CHECK_FALSE(note_unnamed_restart(named, pcs, 3));
  CHECK(same(named, before));

  // unannounced: cause is set, PCs are clamped to three
  Record r = armed();
  CHECK(note_unnamed_restart(r, pcs, 5));
  CHECK_EQ(r.cause, static_cast<uint8_t>(Cause::ESP_RESTART_UNNAMED));
  CHECK_EQ(r.pc_count, 3u);
  CHECK_EQ(r.caller_pc[0], 0x400D0001u);
  CHECK_EQ(r.caller_pc[2], 0x400D0003u);
  // a second esp_restart() in the same shutdown (or a later ESPHome hook) cannot rename it
  CHECK_FALSE(note_unnamed_restart(r, pcs, 1));
  CHECK_FALSE(note_cause(r, Cause::REBOOT, 99));

  // no PCs available (backtrace failed): still named, count 0
  Record none = armed();
  CHECK(note_unnamed_restart(none, nullptr, 3));
  CHECK_EQ(none.pc_count, 0u);
  CHECK_EQ(none.cause, static_cast<uint8_t>(Cause::ESP_RESTART_UNNAMED));
}

TEST_CASE(restart_diag_last_uptime_is_written_at_most_once_per_second) {
  Record r = armed();
  CHECK(tick_uptime(r, 1000));           // first stamp
  const Record before = r;
  CHECK_FALSE(tick_uptime(r, 1000));
  CHECK_FALSE(tick_uptime(r, 1999));
  CHECK(same(r, before));                // no write inside the interval
  CHECK(tick_uptime(r, 2000));
  CHECK_EQ(r.last_up_ms, 2000u);
  // a stage change refreshes the stamp, so the next tick is quiet again
  CHECK(advance_stage(r, Stage::FIRST_LOOP, 2500));
  CHECK_FALSE(tick_uptime(r, 3000));
  CHECK(tick_uptime(r, 3500));
  // a clock that went backwards (should not happen) is rewritten, not wedged
  CHECK(tick_uptime(r, 10));
  CHECK_EQ(r.last_up_ms, 10u);
}

// ---------------------------------------------------------------------------
// Facade over the RTC record: two boots in a row
// ---------------------------------------------------------------------------

TEST_CASE(restart_diag_facade_two_boots_requested_restart) {
  wipe();
  openhvac_test::set_millis(0);
  begin_boot_with(ESP_RST_POWERON, 0x01, 0x01);
  CHECK(previous().ended == Ended::POWER);
  CHECK_FALSE(previous().record_valid);

  set_stage(Stage::SETUP_BEGIN);
  openhvac_test::set_millis(4000);
  set_stage(Stage::TOKENS_DONE);
  tick(4000);  // first loop
  CHECK_EQ(rec().stage, static_cast<uint8_t>(Stage::FIRST_LOOP));
  openhvac_test::set_millis(31000);
  tick(31000);
  CHECK_EQ(rec().stage, static_cast<uint8_t>(Stage::STABLE_30S));
  CHECK_EQ(rec().last_up_ms, 31000u);
  openhvac_test::set_millis(31500);
  note_requested(Cause::SLOT_SWAP);
  note_requested(Cause::SAFE_REBOOT);  // ignored: first note wins

  begin_boot_with(ESP_RST_SW, 0x0C, 0x0C);
  const PrevBoot &p = previous();
  CHECK(p.record_valid);
  CHECK(p.ended == Ended::REQUESTED);
  CHECK(p.cause == Cause::SLOT_SWAP);
  CHECK(p.stage == Stage::STABLE_30S);
  CHECK_EQ(p.last_up_ms, 31500u);
  CHECK_EQ(p.rom_rst[0], 0x0Cu);
  CHECK_EQ(p.began_rom_rst[0], 0x01u);
  // the snapshot is immutable for the rest of the boot: writes to the live record do not change it
  set_stage(Stage::BANNER_STARTED);
  note_requested(Cause::REBOOT);
  CHECK(previous().cause == Cause::SLOT_SWAP);
  CHECK(previous().stage == Stage::STABLE_30S);
}

TEST_CASE(restart_diag_facade_unexplained_and_unnamed_and_crash) {
  // reset right after most of the banner, nothing announced: the exact bench case
  wipe();
  openhvac_test::set_millis(2200);
  begin_boot_with(ESP_RST_POWERON, 0x01, 0x01);
  set_stage(Stage::BANNER_STARTED);
  begin_boot_with(ESP_RST_SW, 0x0C, 0x0C);
  CHECK(previous().ended == Ended::UNEXPLAINED);
  CHECK(previous().stage == Stage::BANNER_STARTED);
  CHECK_EQ(previous().last_up_ms, 2200u);

  // an esp_restart() nobody announced
  const uint32_t pcs[2] = {0x400D1111u, 0x400D2222u};
  set_stage(Stage::FIRST_LOOP);
  testing_handler_with(pcs, 2);
  begin_boot_with(ESP_RST_SW, 0x0C, 0x0C);
  CHECK(previous().ended == Ended::UNNAMED_RESTART);
  CHECK(previous().cause == Cause::ESP_RESTART_UNNAMED);
  CHECK_EQ(previous().caller_pc[0], 0x400D1111u);
  CHECK_EQ(previous().pc_count, 2u);

  // a panic after a named request is still a crash
  note_requested(Cause::PROBATION_ROLLBACK);
  begin_boot_with(ESP_RST_PANIC, 0x0C, 0x0C);
  CHECK(previous().ended == Ended::CRASH);
  CHECK(previous().cause == Cause::PROBATION_ROLLBACK);

  // the shutdown handler cannot be installed on the host
  CHECK_FALSE(install_shutdown_handler());
}

TEST_CASE(restart_diag_does_not_touch_the_system_rtc_store) {
  std::memset(&RtcStateStore::testing_raw(), 0x5A, sizeof(SystemRtcStore));
  wipe();
  begin_boot_with(ESP_RST_SW, 0x0C, 0x0C);
  set_stage(Stage::TOKENS_DONE);
  note_requested(Cause::REBOOT);
  const unsigned char *p = reinterpret_cast<const unsigned char *>(&RtcStateStore::testing_raw());
  bool all_5a = true;
  for (size_t i = 0; i < sizeof(SystemRtcStore); i++) {
    all_5a = all_5a && p[i] == 0x5A;
  }
  CHECK(all_5a);
  reset_system_rtc();  // and the reverse: clearing the lifecycle store leaves the diagnostics record alone
  CHECK(record_valid(rec()));
  CHECK_EQ(rec().stage, static_cast<uint8_t>(Stage::TOKENS_DONE));
}
