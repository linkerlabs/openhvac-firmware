#include "system_rtc_store.h"
#include "restart_diagnostics.h"

#include <cstdio>
#include <cstring>

namespace esphome {
namespace openhvac_core {

// Single unified RTC Fast RAM structure across the entire openhvac_core platform. File-private: RtcStateStore is the only
// accessor. RTC_NOINIT keeps its value across software restarts, panics, watchdog resets and brief sags; it is lost on power loss.
//
// One block, two records: the SystemRtcStore stays FIRST (offset 0, the same symbol position it always had) and the 32-byte restart
// diagnostics record (own magic and version) follows it. A separate RTC_NOINIT variable in another file could be linked BEFORE the
// SystemRtcStore and move it, which would orphan the RTC of the previous image on the first OTA onto this firmware.
struct RtcNoinitBlock {
  SystemRtcStore store;
  restart_diag::Record diag;
};
#ifdef USE_ESP32
static RTC_NOINIT_ATTR RtcNoinitBlock s_rtc_block;
#else
static RtcNoinitBlock s_rtc_block{};
#endif
static_assert(offsetof(RtcNoinitBlock, store) == 0, "the SystemRtcStore must stay first in the RTC block");
static SystemRtcStore &s_rtc = s_rtc_block.store;

static inline bool rtc_valid() { return s_rtc.magic == OPENHVAC_RTC_MAGIC; }

// An RTC store with an invalid magic holds garbage; claim it (zeroed) before writing a note into it.
static void claim_zeroed() {
  if (!rtc_valid()) {
    s_rtc = {};
    s_rtc.magic = OPENHVAC_RTC_MAGIC;
  }
}

// -- validity -------------------------------------------------------------------------------------------------------------------
bool RtcStateStore::is_valid() { return rtc_valid(); }

void RtcStateStore::reset() { s_rtc = {}; }

SystemRtcStore &RtcStateStore::testing_raw() { return s_rtc; }

restart_diag::Record &RtcStateStore::restart_diag_record() { return s_rtc_block.diag; }

// -- boot -----------------------------------------------------------------------------------------------------------------------
RtcBootResult RtcStateStore::begin_boot(uint32_t current_token, bool reset_is_brownout, bool reset_is_unstable) {
  RtcBootResult out;
  // Latch the previous boot's last uptime BEFORE anything below can touch the field (and before record_live_uptime() starts
  // overwriting it with this boot's live uptime). Constant for the whole boot, also across an image change (OTA): the fresh-image
  // branch below clears the live field, but the value is already taken.
  out.prev_uptime_s = rtc_valid() ? s_rtc.live_uptime_sec : 0;
  out.fresh_image = (!rtc_valid() || s_rtc.firmware_token != current_token);

  if (out.fresh_image) {
    // Maiden flight of a newly flashed OTA image, manual slot swap, or cold power-on.
    // Preserve active trial latch or unacknowledged rollback state if set prior to this boot.
    const bool keep_trial = (rtc_valid() && s_rtc.trial_active == 1);
    const uint32_t fallback = rtc_valid() ? s_rtc.fallback_address : 0;
    const uint32_t prev_rollback_count = rtc_valid() ? s_rtc.rollback_count : 0;
    const uint32_t prev_pending_alert = rtc_valid() ? s_rtc.pending_alert : 0;
    const uint32_t prev_fail_code = rtc_valid() ? s_rtc.last_fail_reset_code : 0;
    // Hand-over notes written by the previous boot (possibly of another image) must survive the image change:
    // a manual revert and an OTA rejection are exactly the cases where the next boot runs a different image.
    const bool had_notes = rtc_valid();
    // revert_pending: 1 (requested by the swap) becomes 2 (applied to this image, awaiting delivery); a 2 written by an
    // earlier image belongs to that image and is dropped. Anything else is garbage from an older layout.
    const uint32_t prev_revert_pending = had_notes ? s_rtc.revert_pending : 0;
    // trial_seen / rollback_counted are appended fields: an RTC written by an older image holds garbage there.
    const uint32_t prev_trial_seen = (had_notes && s_rtc.trial_seen == 1) ? 1 : 0;
    const uint32_t prev_rollback_counted = (had_notes && s_rtc.rollback_counted == 1) ? 1 : 0;
    const uint32_t prev_rejection_pending = had_notes ? s_rtc.rejection_pending : 0;
    char prev_rejection_reason[sizeof(s_rtc.rejection_reason)] = {};
    char prev_rejection_brand[sizeof(s_rtc.rejection_found_brand)] = {};
    if (had_notes && prev_rejection_pending == 1) {
      memcpy(prev_rejection_reason, s_rtc.rejection_reason, sizeof(prev_rejection_reason) - 1);
      memcpy(prev_rejection_brand, s_rtc.rejection_found_brand, sizeof(prev_rejection_brand) - 1);
    }

    s_rtc.magic = OPENHVAC_RTC_MAGIC;
    s_rtc.firmware_token = current_token;
    s_rtc.brownout_count = reset_is_brownout ? 1 : 0;
    s_rtc.boot_count = 1;
    // A fresh image starts at 0, or 1 when this very boot follows a crash-class reset (see is_unstable_reset()).
    s_rtc.unstable_reboot_count = reset_is_unstable ? 1 : 0;
    s_rtc.live_uptime_sec = 0;
    s_rtc.trial_active = keep_trial ? 1 : 0;
    s_rtc.fallback_address = fallback;
    s_rtc.rollback_count = prev_rollback_count;
    s_rtc.pending_alert = prev_pending_alert;
    s_rtc.last_fail_reset_code = prev_fail_code;
    s_rtc.revert_pending = (prev_revert_pending == 1) ? 2 : 0;
    s_rtc.trial_seen = prev_trial_seen;
    s_rtc.rollback_counted = prev_rollback_counted;
    s_rtc.rejection_pending = (prev_rejection_pending == 1) ? 1 : 0;
    memcpy(s_rtc.rejection_reason, prev_rejection_reason, sizeof(prev_rejection_reason));
    memcpy(s_rtc.rejection_found_brand, prev_rejection_brand, sizeof(prev_rejection_brand));
  } else {
    // Normal warm restart, crash recovery, or watchdog reboot of the same firmware image.
    if (s_rtc.trial_seen > 1) s_rtc.trial_seen = 0;
    if (s_rtc.rollback_counted > 1) s_rtc.rollback_counted = 0;
    if (s_rtc.revert_pending > 2) s_rtc.revert_pending = 0;
    s_rtc.boot_count++;
    if (reset_is_brownout) {
      s_rtc.brownout_count++;
      // Clean Architecture: Brownout is an external electrical power fault, NOT a software execution bug.
      // Do NOT increment unstable_reboot_count. Electrical dips must never trigger false OTA rollbacks
      // or false Option 2 Safe Recovery lockdowns.
    } else if (reset_is_unstable) {
      // Only crash-class resets (panic, watchdogs) count toward Safe Recovery. A planned reboot (OTA, the HA restart
      // button, App.safe_reboot(), a slot swap) or a power cycle says nothing about the image's health.
      s_rtc.unstable_reboot_count++;
    }
  }
  return out;
}

uint32_t RtcStateStore::boot_count() { return rtc_valid() ? s_rtc.boot_count : 1; }
uint32_t RtcStateStore::brownout_count() { return rtc_valid() ? s_rtc.brownout_count : 0; }
uint32_t RtcStateStore::unstable_reboot_count() { return rtc_valid() ? s_rtc.unstable_reboot_count : 0; }
uint32_t RtcStateStore::firmware_token() { return rtc_valid() ? s_rtc.firmware_token : 0; }

void RtcStateStore::record_live_uptime(uint32_t seconds) { s_rtc.live_uptime_sec = seconds; }

void RtcStateStore::clear_unstable_reboots() {
  if (s_rtc.unstable_reboot_count > 0) {
    s_rtc.unstable_reboot_count = 0;
  }
}

// -- OTA trial latch ------------------------------------------------------------------------------------------------------------
void RtcStateStore::arm_trial(uint32_t fallback_address) {
  s_rtc.magic = OPENHVAC_RTC_MAGIC;
  s_rtc.trial_active = 1;
  s_rtc.fallback_address = fallback_address;
}

void RtcStateStore::cancel_trial() {
  if (rtc_valid()) {
    s_rtc.trial_active = 0;
    s_rtc.fallback_address = 0;
    s_rtc.trial_seen = 0;  // the trial ended (committed, sealed for an OTA, or rolled back and consumed)
  }
}

void RtcStateStore::mark_trial_seen() {
  if (rtc_valid()) {
    s_rtc.trial_seen = 1;
  }
}

bool RtcStateStore::is_trial_active() { return rtc_valid() && s_rtc.trial_active == 1; }

uint32_t RtcStateStore::fallback_address() { return rtc_valid() ? s_rtc.fallback_address : 0; }

// -- rollback alert and counters ------------------------------------------------------------------------------------------------
void RtcStateStore::record_fail_reset_code(uint32_t code) {
  if (!rtc_valid()) {
    // Historical behaviour, kept: claim with the trial and rollback fields cleared; the other counters are not touched.
    s_rtc.magic = OPENHVAC_RTC_MAGIC;
    s_rtc.trial_active = 0;
    s_rtc.fallback_address = 0;
    s_rtc.rollback_count = 0;
    s_rtc.pending_alert = 0;
    s_rtc.trial_seen = 0;
    s_rtc.rollback_counted = 0;
  }
  s_rtc.last_fail_reset_code = code;
}

uint32_t RtcStateStore::fail_reset_code() { return rtc_valid() ? s_rtc.last_fail_reset_code : 0; }
uint32_t RtcStateStore::rollback_count() { return rtc_valid() ? s_rtc.rollback_count : 0; }
bool RtcStateStore::is_alert_pending() { return rtc_valid() && s_rtc.pending_alert == 1; }

void RtcStateStore::acknowledge_alert() {
  if (rtc_valid()) {
    s_rtc.pending_alert = 0;
  }
}

void RtcStateStore::acknowledge_report() {
  if (rtc_valid()) {
    s_rtc.rollback_counted = 0;
  }
}

void RtcStateStore::raise_trial_failure_alert() {
  if (rtc_valid()) {
    // The rollback itself is counted by the boot of the old image (detect_rollback), the same way as every other rollback;
    // trial_seen stays set so that boot finds it.
    s_rtc.pending_alert = 1;
    s_rtc.trial_active = 0;
  }
}

bool RtcStateStore::trial_seen() { return rtc_valid() && s_rtc.trial_seen == 1; }
bool RtcStateStore::rollback_counted() { return rtc_valid() && s_rtc.rollback_counted == 1; }

void RtcStateStore::apply_rollback_bookkeeping(const RtcRollbackBookkeeping &b) {
  if (!rtc_valid()) {
    return;
  }
  if (b.count_it) {
    s_rtc.rollback_count++;
  }
  if (b.unreported) {
    s_rtc.rollback_counted = 1;
  }
  if (b.consume_trial_seen) {
    s_rtc.trial_seen = 0;  // consumed: this rollback is counted once
  }
}

// -- hand-over notes ------------------------------------------------------------------------------------------------------------
void RtcStateStore::note_manual_revert() {
  claim_zeroed();
  s_rtc.revert_pending = 1;
}

bool RtcStateStore::manual_revert_pending() { return rtc_valid() && s_rtc.revert_pending != 0; }

void RtcStateStore::clear_manual_revert() {
  if (rtc_valid()) {
    s_rtc.revert_pending = 0;
  }
}

void RtcStateStore::note_rejection(const char *reason, const char *found_brand) {
  claim_zeroed();
  s_rtc.rejection_pending = 1;
  snprintf(s_rtc.rejection_reason, sizeof(s_rtc.rejection_reason), "%s", reason != nullptr ? reason : "");
  snprintf(s_rtc.rejection_found_brand, sizeof(s_rtc.rejection_found_brand), "%s", found_brand != nullptr ? found_brand : "");
}

bool RtcStateStore::consume_rejection(char *reason, size_t reason_cap, char *found_brand, size_t brand_cap) {
  if (!rtc_valid() || s_rtc.rejection_pending != 1) {
    return false;
  }
  s_rtc.rejection_pending = 0;  // consumed exactly once
  // The RTC text may be unterminated if it was damaged: bound the read.
  char bounded_reason[sizeof(s_rtc.rejection_reason) + 1] = {};
  char bounded_brand[sizeof(s_rtc.rejection_found_brand) + 1] = {};
  memcpy(bounded_reason, s_rtc.rejection_reason, sizeof(s_rtc.rejection_reason));
  memcpy(bounded_brand, s_rtc.rejection_found_brand, sizeof(s_rtc.rejection_found_brand));
  snprintf(reason, reason_cap, "%s", bounded_reason);
  snprintf(found_brand, brand_cap, "%s", bounded_brand);
  return true;
}

}  // namespace openhvac_core
}  // namespace esphome
