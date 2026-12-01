#pragma once

#include <cstddef>
#include <cstdint>

#ifdef USE_ESP32
#include "esp_attr.h"
#endif

namespace esphome {
namespace openhvac_core {

#define OPENHVAC_RTC_MAGIC 0x48564143  // "HVAC" in ASCII

/**
 * @brief Unified Silicon RTC Fast RAM Storage.
 *
 * Consolidates system lifecycle boot metrics, crash counters, and OTA trial
 * rollback latches into a single, cohesive structure that survives
 * software restarts, watchdog panics, and brief power sags.
 *
 * LAYOUT IS A CONTRACT. The RTC survives an OTA: the next image reads what the previous image wrote at the SAME offsets. A field
 * may only be APPENDED (the fresh-image path of RtcStateStore::begin_boot initialises appended fields); never reorder, resize or
 * insert. The static_asserts below pin the layout at compile time (host and device builds).
 */
struct SystemRtcStore {
  uint32_t magic;
  uint32_t firmware_token;
  uint32_t boot_count;
  uint32_t unstable_reboot_count;
  uint32_t brownout_count;
  uint32_t live_uptime_sec;
  uint32_t trial_active;
  uint32_t fallback_address;
  uint32_t rollback_count;
  uint32_t pending_alert;
  uint32_t last_fail_reset_code;
  // Hand-over notes from the boot that is ending to the next boot (firmware history, WP-HIST)
  uint32_t revert_pending;       // 1 = the boot partition was switched on user request (rollback_boot_slot); the next
                                 // boot turns it into 2 = "applied to the running image, not yet delivered to Home
                                 // Assistant" (cleared when device_boot is delivered; an image change drops it)
  uint32_t rejection_pending;    // 1 = an OTA image was rejected just before this reboot
  char rejection_reason[16];     // "no_descriptor" | "invalid_image"
  char rejection_found_brand[16];
  // WP-ID-1b (appended: the RTC survives an OTA, older layouts keep their offsets; the fresh-image path initialises them)
  uint32_t trial_seen;           // 1 = an image booted on OTA probation and has not been committed (a reset now means the
                                 // bootloader rolls it back, and the boot of the OLD image finds this flag)
  uint32_t rollback_counted;     // 1 = a rollback was detected and counted and device_boot has not delivered it yet
};

// The layout contract (see above). 92 bytes: 13 words, two 16-byte texts, two appended words.
static_assert(sizeof(SystemRtcStore) == 92, "SystemRtcStore changed size: the RTC survives an OTA, only APPEND fields");
static_assert(offsetof(SystemRtcStore, magic) == 0, "SystemRtcStore layout");
static_assert(offsetof(SystemRtcStore, firmware_token) == 4, "SystemRtcStore layout");
static_assert(offsetof(SystemRtcStore, boot_count) == 8, "SystemRtcStore layout");
static_assert(offsetof(SystemRtcStore, unstable_reboot_count) == 12, "SystemRtcStore layout");
static_assert(offsetof(SystemRtcStore, brownout_count) == 16, "SystemRtcStore layout");
static_assert(offsetof(SystemRtcStore, live_uptime_sec) == 20, "SystemRtcStore layout");
static_assert(offsetof(SystemRtcStore, trial_active) == 24, "SystemRtcStore layout");
static_assert(offsetof(SystemRtcStore, fallback_address) == 28, "SystemRtcStore layout");
static_assert(offsetof(SystemRtcStore, rollback_count) == 32, "SystemRtcStore layout");
static_assert(offsetof(SystemRtcStore, pending_alert) == 36, "SystemRtcStore layout");
static_assert(offsetof(SystemRtcStore, last_fail_reset_code) == 40, "SystemRtcStore layout");
static_assert(offsetof(SystemRtcStore, revert_pending) == 44, "SystemRtcStore layout");
static_assert(offsetof(SystemRtcStore, rejection_pending) == 48, "SystemRtcStore layout");
static_assert(offsetof(SystemRtcStore, rejection_reason) == 52, "SystemRtcStore layout");
static_assert(offsetof(SystemRtcStore, rejection_found_brand) == 68, "SystemRtcStore layout");
static_assert(offsetof(SystemRtcStore, trial_seen) == 84, "SystemRtcStore layout");
static_assert(offsetof(SystemRtcStore, rollback_counted) == 88, "SystemRtcStore layout");

namespace restart_diag {
struct Record;  // restart_diagnostics.h: the 32-byte restart-provenance record, a neighbour of SystemRtcStore (NOT a member of it)
}

/** What begin_boot() tells SystemLifecycle::init. */
struct RtcBootResult {
  bool fresh_image{false};       // magic invalid or another firmware token: a new image, a swapped slot or a cold power-on
  uint32_t prev_uptime_s{0};     // the previous boot's last live uptime (0 when the RTC was invalid), latched before any write
};

/** Bookkeeping that detect_rollback applies after it classified a rollback. */
struct RtcRollbackBookkeeping {
  bool count_it{false};          // rollback_count++
  bool unreported{false};        // rollback_counted = 1 (until device_boot delivers it)
  bool consume_trial_seen{false};  // trial_seen = 0 (this rollback is counted once)
};

/**
 * @brief The ONLY code that touches the RTC state (RTC_NOINIT). Everything else asks it for intent-revealing operations.
 *
 * Before this class SystemLifecycle and OtaSlotManager wrote the raw global from 109 places, each repeating the
 * `magic == OPENHVAC_RTC_MAGIC` check by hand. Now the validity rule, the claim of an uninitialised store, the fresh-image
 * migration and every latch live here, next to the layout contract. The RTC is process-wide hardware state, so the facade is
 * static on purpose (it does not pretend to be injectable).
 *
 * Rules: a getter on an invalid store returns its neutral value; a setter on an invalid store does nothing unless it is one of the
 * explicit "claim" operations (documented per method; they reproduce the behaviour the callers always had).
 */
class RtcStateStore {
 public:
  // -- validity --------------------------------------------------------------------------------------------------------------
  static bool is_valid();
  /// Test hook and cold-boot helper: clears the whole store (magic invalid).
  static void reset();
  /// Tests only: the raw store, so a test can simulate "what the previous boot left behind". Production code must not call it.
  static SystemRtcStore &testing_raw();
  /// Storage of the restart-diagnostics record (restart_diagnostics.{h,cpp} owns its meaning). It shares ONE RTC_NOINIT block with
  /// the SystemRtcStore, defined at the same place, so adding it does not move the SystemRtcStore in the RTC (the RTC survives an OTA).
  static restart_diag::Record &restart_diag_record();

  // -- boot (SystemLifecycle::init) -------------------------------------------------------------------------------------------
  /// The one place that migrates the RTC across boots. Fresh image: keep the trial latch, fallback address, rollback count,
  /// pending alert, last fail code and the hand-over notes (revert 1 -> 2, trial_seen, rollback_counted, rejection), reset the boot
  /// counters. Same image (warm restart / crash / watchdog): sanitise the appended fields, boot_count++, brownout_count++ on a
  /// brownout, unstable_reboot_count++ on a crash-class reset (never on a brownout: electrical dips must not trigger rollbacks).
  static RtcBootResult begin_boot(uint32_t current_token, bool reset_is_brownout, bool reset_is_unstable);

  static uint32_t boot_count();            // 1 when invalid
  static uint32_t brownout_count();        // 0 when invalid
  static uint32_t unstable_reboot_count(); // 0 when invalid
  static uint32_t firmware_token();        // 0 when invalid
  static void record_live_uptime(uint32_t seconds);
  /// Zero the crash counter (only writes when it is not already zero: no needless RTC write).
  static void clear_unstable_reboots();

  // -- OTA trial latch ---------------------------------------------------------------------------------------------------------
  /// Claims the store (magic only, no zeroing: the historical behaviour) and arms the trial with its fallback address.
  static void arm_trial(uint32_t fallback_address);
  /// trial_active = 0, fallback = 0, trial_seen = 0 (the trial ended: committed, sealed for an OTA, or rolled back and consumed).
  static void cancel_trial();
  static void mark_trial_seen();
  static bool is_trial_active();
  static uint32_t fallback_address();      // 0 when invalid

  // -- rollback alert and counters --------------------------------------------------------------------------------------------
  /// A qualification failure: remember the reset code. On an invalid store it claims the store first (magic plus the trial and
  /// rollback fields zeroed; the other counters are left untouched, exactly as before).
  static void record_fail_reset_code(uint32_t code);
  static uint32_t fail_reset_code();       // 0 when invalid
  static uint32_t rollback_count();        // 0 when invalid
  static bool is_alert_pending();
  static void acknowledge_alert();
  static void acknowledge_report();        // rollback_counted = 0
  /// A critical qualification failure: pending_alert = 1 and trial_active = 0 (trial_seen stays: the old image's boot finds it).
  static void raise_trial_failure_alert();
  /// Inputs of the rollback decision: both false on an invalid store.
  static bool trial_seen();
  static bool rollback_counted();
  static void apply_rollback_bookkeeping(const RtcRollbackBookkeeping &b);

  // -- hand-over notes to the next boot ---------------------------------------------------------------------------------------
  /// Both note_* claim an invalid store first (zeroed, magic set).
  static void note_manual_revert();
  static bool manual_revert_pending();
  static void clear_manual_revert();
  static void note_rejection(const char *reason, const char *found_brand);
  /// Returns true exactly once per note; the texts are bounded even if the RTC text was damaged.
  static bool consume_rejection(char *reason, size_t reason_cap, char *found_brand, size_t brand_cap);
};

/// Cold-boot state for tests: clears the RTC store and the previous-uptime latch (defined with SystemLifecycle).
void reset_system_rtc();

}  // namespace openhvac_core
}  // namespace esphome
