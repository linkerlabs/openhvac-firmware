// RtcStateStore: the only accessor of the RTC state. Pins the memory layout (the RTC survives an OTA), the invalid-store rules, the
// claim semantics (including the historical record_fail_reset_code quirk), the boot migration (fresh image vs warm restart) and the
// hand-over notes. The behaviour is the one SystemLifecycle / OtaSlotManager always had: these are characterization tests.

#include "framework/test_framework.h"
#include "modules/lifecycle/system_rtc_store.h"

#include <cstring>
#include <string>

using namespace esphome::openhvac_core;

namespace {

SystemRtcStore &raw() { return RtcStateStore::testing_raw(); }

// What a previous boot of a different image (or a power glitch) can leave behind: bytes that are not zero and not the magic.
void fill_with_garbage() { std::memset(&raw(), 0xA5, sizeof(SystemRtcStore)); }

constexpr uint32_t TOKEN_A = 0x1111AAAAu;
constexpr uint32_t TOKEN_B = 0x2222BBBBu;

}  // namespace

// ---------------------------------------------------------------------------
// Layout contract
// ---------------------------------------------------------------------------

TEST_CASE(rtc_layout_is_a_contract_across_ota) {
  // The same numbers are static_asserts in the header; this keeps them visible in the test report and next to the magic.
  CHECK_EQ(sizeof(SystemRtcStore), 92u);
  CHECK_EQ(OPENHVAC_RTC_MAGIC, 0x48564143);
  CHECK_EQ(offsetof(SystemRtcStore, magic), 0u);
  CHECK_EQ(offsetof(SystemRtcStore, firmware_token), 4u);
  CHECK_EQ(offsetof(SystemRtcStore, unstable_reboot_count), 12u);
  CHECK_EQ(offsetof(SystemRtcStore, trial_active), 24u);
  CHECK_EQ(offsetof(SystemRtcStore, fallback_address), 28u);
  CHECK_EQ(offsetof(SystemRtcStore, pending_alert), 36u);
  CHECK_EQ(offsetof(SystemRtcStore, revert_pending), 44u);
  CHECK_EQ(offsetof(SystemRtcStore, rejection_reason), 52u);
  CHECK_EQ(offsetof(SystemRtcStore, rejection_found_brand), 68u);
  CHECK_EQ(offsetof(SystemRtcStore, trial_seen), 84u);       // appended by WP-ID-1b
  CHECK_EQ(offsetof(SystemRtcStore, rollback_counted), 88u); // appended by WP-ID-1b
}

// ---------------------------------------------------------------------------
// An invalid store: neutral getters, setters that do nothing
// ---------------------------------------------------------------------------

TEST_CASE(rtc_invalid_store_returns_neutral_values_and_ignores_setters) {
  reset_system_rtc();
  CHECK_FALSE(RtcStateStore::is_valid());
  CHECK_EQ(RtcStateStore::boot_count(), 1u);  // the one neutral value that is not 0: "this is the first boot"
  CHECK_EQ(RtcStateStore::brownout_count(), 0u);
  CHECK_EQ(RtcStateStore::unstable_reboot_count(), 0u);
  CHECK_EQ(RtcStateStore::firmware_token(), 0u);
  CHECK_FALSE(RtcStateStore::is_trial_active());
  CHECK_EQ(RtcStateStore::fallback_address(), 0u);
  CHECK_EQ(RtcStateStore::fail_reset_code(), 0u);
  CHECK_EQ(RtcStateStore::rollback_count(), 0u);
  CHECK_FALSE(RtcStateStore::is_alert_pending());
  CHECK_FALSE(RtcStateStore::trial_seen());
  CHECK_FALSE(RtcStateStore::rollback_counted());
  CHECK_FALSE(RtcStateStore::manual_revert_pending());

  fill_with_garbage();  // invalid magic, non-zero bytes everywhere
  CHECK_FALSE(RtcStateStore::is_valid());
  SystemRtcStore before;
  std::memcpy(&before, &raw(), sizeof(before));
  RtcStateStore::cancel_trial();
  RtcStateStore::mark_trial_seen();
  RtcStateStore::acknowledge_alert();
  RtcStateStore::acknowledge_report();
  RtcStateStore::clear_manual_revert();
  RtcStateStore::raise_trial_failure_alert();
  RtcRollbackBookkeeping b;
  b.count_it = b.unreported = b.consume_trial_seen = true;
  RtcStateStore::apply_rollback_bookkeeping(b);
  CHECK_EQ(std::memcmp(&before, &raw(), sizeof(before)), 0);  // not one byte changed
  reset_system_rtc();
}

// ---------------------------------------------------------------------------
// Claim semantics
// ---------------------------------------------------------------------------

TEST_CASE(rtc_hand_over_notes_claim_an_invalid_store_zeroed) {
  fill_with_garbage();
  RtcStateStore::note_manual_revert();
  CHECK(RtcStateStore::is_valid());
  CHECK_EQ(raw().revert_pending, 1u);
  CHECK_EQ(raw().boot_count, 0u);           // zeroed, not garbage
  CHECK_EQ(raw().rollback_count, 0u);
  CHECK_EQ(raw().rejection_reason[0], '\0');
  CHECK(RtcStateStore::manual_revert_pending());

  fill_with_garbage();
  RtcStateStore::note_rejection("invalid_image", "daikin");
  CHECK(RtcStateStore::is_valid());
  CHECK_EQ(raw().rejection_pending, 1u);
  CHECK_EQ(raw().unstable_reboot_count, 0u);
  reset_system_rtc();
}

TEST_CASE(rtc_record_fail_reset_code_claims_only_the_trial_and_rollback_fields_historical_behaviour) {
  // Pinned on purpose: this is what the code has always done. The other counters of a claimed-from-garbage store are NOT cleared.
  fill_with_garbage();
  RtcStateStore::record_fail_reset_code(7);
  CHECK(RtcStateStore::is_valid());
  CHECK_EQ(RtcStateStore::fail_reset_code(), 7u);
  CHECK_EQ(raw().trial_active, 0u);
  CHECK_EQ(raw().fallback_address, 0u);
  CHECK_EQ(raw().rollback_count, 0u);
  CHECK_EQ(raw().pending_alert, 0u);
  CHECK_EQ(raw().trial_seen, 0u);
  CHECK_EQ(raw().rollback_counted, 0u);
  CHECK_EQ(raw().boot_count, 0xA5A5A5A5u);  // untouched garbage: a quirk worth a separate look, not changed by the refactor
  reset_system_rtc();
}

TEST_CASE(rtc_arm_trial_claims_only_the_magic) {
  fill_with_garbage();
  RtcStateStore::arm_trial(0x00200000u);
  CHECK(RtcStateStore::is_valid());
  CHECK(RtcStateStore::is_trial_active());
  CHECK_EQ(RtcStateStore::fallback_address(), 0x00200000u);
  CHECK_EQ(raw().boot_count, 0xA5A5A5A5u);  // same historical behaviour: no zeroing
  reset_system_rtc();
}

// ---------------------------------------------------------------------------
// Boot migration: fresh image
// ---------------------------------------------------------------------------

TEST_CASE(rtc_begin_boot_on_an_invalid_store_is_a_cold_start) {
  fill_with_garbage();
  const RtcBootResult r = RtcStateStore::begin_boot(TOKEN_A, false, false);
  CHECK(r.fresh_image);
  CHECK_EQ(r.prev_uptime_s, 0u);  // nothing trustworthy to latch
  CHECK(RtcStateStore::is_valid());
  CHECK_EQ(RtcStateStore::firmware_token(), TOKEN_A);
  CHECK_EQ(RtcStateStore::boot_count(), 1u);
  CHECK_EQ(RtcStateStore::brownout_count(), 0u);
  CHECK_EQ(RtcStateStore::unstable_reboot_count(), 0u);
  CHECK_FALSE(RtcStateStore::is_trial_active());
  CHECK_EQ(raw().rejection_pending, 0u);
  CHECK_EQ(raw().revert_pending, 0u);

  fill_with_garbage();
  RtcStateStore::begin_boot(TOKEN_A, true, false);  // cold start that follows a brownout
  CHECK_EQ(RtcStateStore::brownout_count(), 1u);
  CHECK_EQ(RtcStateStore::unstable_reboot_count(), 0u);
  fill_with_garbage();
  RtcStateStore::begin_boot(TOKEN_A, false, true);  // cold start that follows a crash-class reset
  CHECK_EQ(RtcStateStore::unstable_reboot_count(), 1u);
  CHECK_EQ(RtcStateStore::brownout_count(), 0u);
  reset_system_rtc();
}

TEST_CASE(rtc_begin_boot_fresh_image_keeps_the_trial_rollback_state_and_the_notes) {
  reset_system_rtc();
  RtcStateStore::begin_boot(TOKEN_A, false, false);
  RtcStateStore::arm_trial(0x00200000u);
  RtcStateStore::record_fail_reset_code(9);
  raw().rollback_count = 3;
  raw().pending_alert = 1;
  raw().trial_seen = 1;
  raw().rollback_counted = 1;
  raw().revert_pending = 1;
  raw().live_uptime_sec = 77;
  RtcStateStore::note_rejection("no_descriptor", "midea");
  raw().boot_count = 41;
  raw().unstable_reboot_count = 2;

  const RtcBootResult r = RtcStateStore::begin_boot(TOKEN_B, false, false);  // another image: the new slot booted
  CHECK(r.fresh_image);
  CHECK_EQ(r.prev_uptime_s, 77u);                // latched before anything was rewritten
  CHECK_EQ(raw().live_uptime_sec, 0u);
  CHECK_EQ(RtcStateStore::firmware_token(), TOKEN_B);
  CHECK_EQ(RtcStateStore::boot_count(), 1u);     // counters restart for the new image
  CHECK_EQ(RtcStateStore::unstable_reboot_count(), 0u);
  CHECK(RtcStateStore::is_trial_active());       // preserved
  CHECK_EQ(RtcStateStore::fallback_address(), 0x00200000u);
  CHECK_EQ(RtcStateStore::rollback_count(), 3u);
  CHECK(RtcStateStore::is_alert_pending());
  CHECK_EQ(RtcStateStore::fail_reset_code(), 9u);
  CHECK(RtcStateStore::trial_seen());
  CHECK(RtcStateStore::rollback_counted());
  CHECK_EQ(raw().revert_pending, 2u);            // a requested revert (1) is now "applied, not yet delivered" (2)
  char reason[32] = {};
  char brand[32] = {};
  CHECK(RtcStateStore::consume_rejection(reason, sizeof(reason), brand, sizeof(brand)));
  CHECK_EQ(std::string(reason), "no_descriptor");
  CHECK_EQ(std::string(brand), "midea");
  reset_system_rtc();
}

TEST_CASE(rtc_begin_boot_fresh_image_drops_stale_or_garbage_notes) {
  reset_system_rtc();
  RtcStateStore::begin_boot(TOKEN_A, false, false);
  raw().revert_pending = 2;      // written by an earlier image: belongs to that image
  raw().trial_seen = 7;          // garbage from an older layout
  raw().rollback_counted = 9;
  raw().rejection_pending = 2;   // not exactly 1: not a pending note
  std::strcpy(raw().rejection_reason, "stale");
  RtcStateStore::begin_boot(TOKEN_B, false, false);
  CHECK_EQ(raw().revert_pending, 0u);
  CHECK_EQ(raw().trial_seen, 0u);
  CHECK_EQ(raw().rollback_counted, 0u);
  CHECK_EQ(raw().rejection_pending, 0u);
  CHECK_EQ(raw().rejection_reason[0], '\0');
  reset_system_rtc();
}

// ---------------------------------------------------------------------------
// Boot migration: warm restart of the same image
// ---------------------------------------------------------------------------

TEST_CASE(rtc_begin_boot_warm_restart_counts_and_sanitises) {
  reset_system_rtc();
  RtcStateStore::begin_boot(TOKEN_A, false, false);
  CHECK_EQ(RtcStateStore::boot_count(), 1u);

  RtcBootResult r = RtcStateStore::begin_boot(TOKEN_A, false, false);  // planned restart: only the boot counter moves
  CHECK_FALSE(r.fresh_image);
  CHECK_EQ(RtcStateStore::boot_count(), 2u);
  CHECK_EQ(RtcStateStore::unstable_reboot_count(), 0u);
  CHECK_EQ(RtcStateStore::brownout_count(), 0u);

  RtcStateStore::begin_boot(TOKEN_A, false, true);  // panic / watchdog
  CHECK_EQ(RtcStateStore::unstable_reboot_count(), 1u);
  RtcStateStore::begin_boot(TOKEN_A, false, true);
  CHECK_EQ(RtcStateStore::unstable_reboot_count(), 2u);

  RtcStateStore::begin_boot(TOKEN_A, true, true);  // a brownout NEVER counts as unstable, even if flagged both ways
  CHECK_EQ(RtcStateStore::brownout_count(), 1u);
  CHECK_EQ(RtcStateStore::unstable_reboot_count(), 2u);
  CHECK_EQ(RtcStateStore::boot_count(), 5u);

  raw().live_uptime_sec = 123;
  r = RtcStateStore::begin_boot(TOKEN_A, false, false);
  CHECK_EQ(r.prev_uptime_s, 123u);

  raw().trial_seen = 5;
  raw().rollback_counted = 5;
  raw().revert_pending = 5;
  RtcStateStore::begin_boot(TOKEN_A, false, false);
  CHECK_EQ(raw().trial_seen, 0u);
  CHECK_EQ(raw().rollback_counted, 0u);
  CHECK_EQ(raw().revert_pending, 0u);
  reset_system_rtc();
}

// ---------------------------------------------------------------------------
// Trial, alert, bookkeeping
// ---------------------------------------------------------------------------

TEST_CASE(rtc_trial_latch_lifecycle) {
  reset_system_rtc();
  RtcStateStore::begin_boot(TOKEN_A, false, false);
  RtcStateStore::arm_trial(0x00010000u);
  CHECK(RtcStateStore::is_trial_active());
  RtcStateStore::mark_trial_seen();
  CHECK(RtcStateStore::trial_seen());
  RtcStateStore::cancel_trial();  // the trial ended: latch, fallback and the trial_seen flag all go
  CHECK_FALSE(RtcStateStore::is_trial_active());
  CHECK_EQ(RtcStateStore::fallback_address(), 0u);
  CHECK_FALSE(RtcStateStore::trial_seen());

  raw().trial_active = 2;  // only exactly 1 means "on trial"
  CHECK_FALSE(RtcStateStore::is_trial_active());
  reset_system_rtc();
}

TEST_CASE(rtc_critical_failure_alert_keeps_trial_seen_for_the_old_image) {
  reset_system_rtc();
  RtcStateStore::begin_boot(TOKEN_A, false, false);
  RtcStateStore::arm_trial(0x00010000u);
  RtcStateStore::mark_trial_seen();
  RtcStateStore::raise_trial_failure_alert();
  CHECK(RtcStateStore::is_alert_pending());
  CHECK_FALSE(RtcStateStore::is_trial_active());
  CHECK(RtcStateStore::trial_seen());  // the boot of the old image finds it and counts the rollback
  RtcStateStore::acknowledge_alert();
  CHECK_FALSE(RtcStateStore::is_alert_pending());
  reset_system_rtc();
}

TEST_CASE(rtc_rollback_bookkeeping_flags_are_independent) {
  reset_system_rtc();
  RtcStateStore::begin_boot(TOKEN_A, false, false);
  raw().trial_seen = 1;
  RtcRollbackBookkeeping only_count;
  only_count.count_it = true;
  RtcStateStore::apply_rollback_bookkeeping(only_count);
  CHECK_EQ(RtcStateStore::rollback_count(), 1u);
  CHECK_FALSE(RtcStateStore::rollback_counted());
  CHECK(RtcStateStore::trial_seen());

  RtcRollbackBookkeeping rest;
  rest.unreported = true;
  rest.consume_trial_seen = true;
  RtcStateStore::apply_rollback_bookkeeping(rest);
  CHECK_EQ(RtcStateStore::rollback_count(), 1u);  // not counted twice
  CHECK(RtcStateStore::rollback_counted());
  CHECK_FALSE(RtcStateStore::trial_seen());
  RtcStateStore::acknowledge_report();
  CHECK_FALSE(RtcStateStore::rollback_counted());
  reset_system_rtc();
}

TEST_CASE(rtc_clear_unstable_reboots_and_live_uptime) {
  reset_system_rtc();
  RtcStateStore::begin_boot(TOKEN_A, false, true);
  CHECK_EQ(RtcStateStore::unstable_reboot_count(), 1u);
  RtcStateStore::clear_unstable_reboots();
  CHECK_EQ(RtcStateStore::unstable_reboot_count(), 0u);
  RtcStateStore::clear_unstable_reboots();  // already zero: stays zero
  CHECK_EQ(RtcStateStore::unstable_reboot_count(), 0u);
  RtcStateStore::record_live_uptime(31);
  CHECK_EQ(raw().live_uptime_sec, 31u);
  reset_system_rtc();
}

// ---------------------------------------------------------------------------
// The rejection note
// ---------------------------------------------------------------------------

TEST_CASE(rtc_rejection_note_is_consumed_once_and_its_text_is_bounded) {
  reset_system_rtc();
  RtcStateStore::begin_boot(TOKEN_A, false, false);
  RtcStateStore::note_rejection("a_reason_text_that_is_far_too_long_for_the_field", nullptr);
  char reason[40] = {};
  char brand[40] = {};
  CHECK(RtcStateStore::consume_rejection(reason, sizeof(reason), brand, sizeof(brand)));
  CHECK_EQ(std::string(reason).size(), 15u);  // 16-byte field: 15 characters plus the terminator
  CHECK_EQ(std::string(brand), "");           // a null brand is an empty text
  CHECK_FALSE(RtcStateStore::consume_rejection(reason, sizeof(reason), brand, sizeof(brand)));  // exactly once

  // damaged RTC text: no terminator inside the field must never be read past it
  RtcStateStore::note_rejection("x", "y");
  std::memset(raw().rejection_reason, 'Z', sizeof(raw().rejection_reason));
  std::memset(raw().rejection_found_brand, 'Q', sizeof(raw().rejection_found_brand));
  char small_reason[8] = {};
  char big_brand[40] = {};
  CHECK(RtcStateStore::consume_rejection(small_reason, sizeof(small_reason), big_brand, sizeof(big_brand)));
  CHECK_EQ(std::string(small_reason).size(), 7u);   // the caller's capacity bounds it too
  CHECK_EQ(std::string(big_brand).size(), 16u);     // the whole damaged field, nothing beyond it
  reset_system_rtc();
}

TEST_CASE(rtc_reset_system_rtc_clears_the_store) {
  RtcStateStore::begin_boot(TOKEN_A, false, false);
  CHECK(RtcStateStore::is_valid());
  reset_system_rtc();
  CHECK_FALSE(RtcStateStore::is_valid());
  CHECK_EQ(raw().firmware_token, 0u);
}
