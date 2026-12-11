#pragma once

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <string>
#include <functional>
#include "kv_payload.h"
#include "../telemetry/field_groups.h"

namespace esphome {
namespace openhvac_core {

// ==============================================================================
// 1. Domain Event Enums
// ==============================================================================

enum class BusDirection : uint8_t {
  TX = 0,
  RX = 1
};

inline const char *bus_direction_str(BusDirection dir) {
  return (dir == BusDirection::TX) ? "TX ->" : "RX <-";
}

enum class OpenHvacEventType : uint8_t {
  OTA_ROLLBACK,
  FLASH_STABILITY_SEALED,
  OTA_TRIAL_STARTED,
  SAFE_RECOVERY_ENTERED,
  SAFE_RECOVERY_CLEARED,
  OTA_SLOT_SWAP_INITIATED,
  SLOT_SWAP_REFUSED,
  POWER_FAULT_TRIGGERED,
  POWER_FAULT_CLEARED,
  PROFILE_MISMATCH,
  OTA_REJECTED,
  OTA_FAILED,
  DEVICE_BOOT,
  BUS_STATUS_CHANGED,
  RECIPE_CHANGED,
  VERBOSE_DEBUG_CHANGED,
  TRIAL_EXTENDED,
  SETUP_STATE_CHANGED,
};

inline const char *openhvac_event_type_to_str(OpenHvacEventType type) {
  switch (type) {
    case OpenHvacEventType::OTA_ROLLBACK:           return "ota_rollback";
    case OpenHvacEventType::FLASH_STABILITY_SEALED: return "flash_stability_sealed";
    case OpenHvacEventType::OTA_TRIAL_STARTED:      return "ota_trial_started";
    case OpenHvacEventType::SAFE_RECOVERY_ENTERED:  return "safe_recovery_entered";
    case OpenHvacEventType::SAFE_RECOVERY_CLEARED:  return "safe_recovery_cleared";
    case OpenHvacEventType::OTA_SLOT_SWAP_INITIATED: return "ota_slot_swap_initiated";
    case OpenHvacEventType::SLOT_SWAP_REFUSED:      return "slot_swap_refused";
    case OpenHvacEventType::POWER_FAULT_TRIGGERED:  return "power_fault_triggered";
    case OpenHvacEventType::POWER_FAULT_CLEARED:    return "power_fault_cleared";
    case OpenHvacEventType::PROFILE_MISMATCH:       return "profile_mismatch";
    case OpenHvacEventType::OTA_REJECTED:           return "ota_rejected";
    case OpenHvacEventType::OTA_FAILED:             return "ota_failed";
    case OpenHvacEventType::DEVICE_BOOT:            return "device_boot";
    case OpenHvacEventType::BUS_STATUS_CHANGED:     return "bus_status_changed";
    case OpenHvacEventType::RECIPE_CHANGED:         return "recipe_changed";
    case OpenHvacEventType::VERBOSE_DEBUG_CHANGED:  return "verbose_debug_changed";
    case OpenHvacEventType::TRIAL_EXTENDED:         return "trial_extended";
    case OpenHvacEventType::SETUP_STATE_CHANGED:    return "setup_state_changed";
    default:                                        return "unknown";
  }
}

// Canonical Home Assistant event namespace identifiers
static constexpr const char *HA_EVENT_PREFIX = "esphome.";
static constexpr const char *HA_OPENHVAC_EVENT_TAG = "openhvac_event";
static constexpr const char *HA_OPENHVAC_EVENT_NAME = "esphome.openhvac_event";

// Wire payload dictionary keys (Home Assistant Native API event data map)
namespace event_keys {
static constexpr const char *MAC               = "mac";
static constexpr const char *EVENT             = "event";
static constexpr const char *FAILED_SLOT       = "failed_slot";
static constexpr const char *FAILED_VER        = "failed_ver";
static constexpr const char *REVERTED_SLOT     = "reverted_slot";
static constexpr const char *REASON            = "reason";
static constexpr const char *ROLLBACK_COUNT    = "rollback_count";
static constexpr const char *SLOT              = "slot";
static constexpr const char *UPTIME_S          = "uptime_s";
static constexpr const char *NEWEST_KNOWN      = "newest_known";
static constexpr const char *DETECTED          = "detected";
static constexpr const char *DIP_MV            = "dip_mv";
static constexpr const char *SUPPLY_MV         = "supply_mv";
static constexpr const char *VERSION           = "version";
static constexpr const char *PROBATION_S       = "probation_s";
static constexpr const char *BOOT_COUNT        = "boot_count";
static constexpr const char *UNSTABLE_BOOTS    = "unstable_boots";
static constexpr const char *RESET_REASON      = "reset_reason";
static constexpr const char *BUS_SUPPRESSED    = "bus_suppressed";
static constexpr const char *HVAC_DISABLED     = "hvac_disabled";
static constexpr const char *FROM_SLOT         = "from_slot";
static constexpr const char *TARGET_SLOT       = "target_slot";
static constexpr const char *TARGET_VERSION    = "target_version";
static constexpr const char *FOUND_BRAND       = "found_brand";
static constexpr const char *RUNNING_BRAND     = "running_brand";
static constexpr const char *AFTER_REBOOT      = "after_reboot";
static constexpr const char *WIFI_GATE         = "wifi_gate";
static constexpr const char *STAGE             = "stage";
static constexpr const char *PROGRESS_PCT      = "progress_pct";
static constexpr const char *CEILING_S         = "ceiling_s";
static constexpr const char *ENABLED           = "enabled";
static constexpr const char *STATUS            = "status";
static constexpr const char *PREVIOUS          = "previous";
static constexpr const char *HVAC_ONLINE       = "hvac_online";
static constexpr const char *LATENCY_MS        = "latency_ms";
static constexpr const char *SOURCE            = "source";
static constexpr const char *BRAND             = "brand";
static constexpr const char *PERSISTED         = "persisted";
static constexpr const char *STATE             = "state";
static constexpr const char *CHANGED           = "changed";
}  // namespace event_keys

// Wire default fallback strings, partition labels & diagnostic sentinels
namespace event_defaults {
static constexpr const char *SLOT_OTA_0        = "ota_0";
static constexpr const char *SLOT_OTA_1        = "ota_1";
static constexpr const char *UNKNOWN           = "unknown";
static constexpr const char *BOOTLOOP_DETECTED = "bootloop_detected";
static constexpr const char *NOMINAL           = "nominal";
static constexpr const char *ACTIVE            = "active";
static constexpr const char *SYNCED            = "synced";
static constexpr const char *BOOL_TRUE         = "true";
static constexpr const char *BOOL_FALSE        = "false";
}  // namespace event_defaults

// ==============================================================================
// 2. Domain Event Payloads (POD Structs - Zero Heap Allocations)
// ==============================================================================

/**
 * Owned, bounded text for event payloads. Latched events outlive the code that built them (they wait for the Home
 * Assistant connection), so a payload must never hold a `const char *` that points at a temporary or at storage that
 * can change. FixedText copies (and truncates) on construction, and converts to `const char *` for reading.
 */
template <size_t N>
struct FixedText {
  char text[N]{};

  FixedText() = default;
  FixedText(const char *s) { this->assign(s); }  // NOLINT: implicit on purpose, so `{"ota_1", ...}` keeps working

  void assign(const char *s) {
    size_t n = 0;
    if (s != nullptr) {
      while (n + 1 < N && s[n] != '\0') {
        this->text[n] = s[n];
        n++;
      }
    }
    this->text[n] = '\0';
  }

  const char *c_str() const { return this->text; }
  bool empty() const { return this->text[0] == '\0'; }
  operator const char *() const { return this->text; }  // NOLINT: read-only view for strcmp / comparisons
};

/**
 * Emitted when bootloader rolls back an invalid/crashing trial slot.
 */
struct OtaRollbackEvent {
  FixedText<8> failed_slot{event_defaults::SLOT_OTA_1};
  FixedText<24> failed_ver{event_defaults::UNKNOWN};
  FixedText<8> reverted_slot{event_defaults::SLOT_OTA_0};
  FixedText<24> reason{event_defaults::BOOTLOOP_DETECTED};
  uint32_t rollback_count{0};
};

/**
 * Emitted when power rail integrity drops below safe margin or recovers.
 */
struct PowerFaultEvent {
  bool        in_fault{false};
  int32_t     dip_mv{0};
  uint32_t    supply_mv{0};
  const char *reason{event_defaults::NOMINAL};

  bool operator==(const PowerFaultEvent &other) const {
    if (this->in_fault != other.in_fault) {
      return false;
    }
    if (this->reason == other.reason) {
      return true;
    }
    if (this->reason != nullptr && other.reason != nullptr) {
      return strcmp(this->reason, other.reason) == 0;
    }
    return false;
  }
  bool operator!=(const PowerFaultEvent &other) const {
    return !(*this == other);
  }
};

/**
 * Emitted when the HVAC bus verdict (`status`) or the AC link (`hvac_online`) changes: the single bus event.
 * status: bus_state_to_key() ("boot_grace", "synced", "cable_disconnected", "polarity_inverted", "noisy", "parity_error",
 *         "protocol_mismatch"); reason: why ("active", "bus_silent", "timeout", "framing_fault", or the status key).
 * `previous` (the last status that reached Home Assistant) is added by the dispatcher when it sends. All text is a
 * string literal owned by the bus monitor, so the debouncer may keep the event.
 */
struct BusStatusEvent {
  const char *status{"boot_grace"};
  bool        hvac_online{false};
  uint16_t    latency_ms{0};
  const char *reason{""};
  const char *previous{"boot_grace"};  // set by the dispatcher when it sends: the last status that reached Home Assistant

  bool operator==(const BusStatusEvent &other) const {
    // Latency and reason alone never make a new event (latency drifts every poll).
    return this->hvac_online == other.hvac_online &&
           (this->status == other.status || (this->status != nullptr && other.status != nullptr &&
                                             strcmp(this->status, other.status) == 0));
  }
  bool operator!=(const BusStatusEvent &other) const { return !(*this == other); }
};

/**
 * Emitted by BusMonitor whenever a raw UART packet is snooped on TX or RX lines.
 */
struct BusFrameEvent {
  uint32_t     timestamp_ms{0};
  BusDirection dir{BusDirection::RX};
  const uint8_t *data{nullptr};
  size_t       len{0};
};

/**
 * Emitted once when valid bi-directional HVAC communication is first confirmed.
 */
struct HvacOnlineEvent {
  uint32_t boot_latency_ms{0};
  int      uart_port{-1};
  uint8_t  sync_byte{0};
};

/**
 * Emitted when the Wi-Fi station connects and obtains an IPv4 lease.
 */
struct WifiConnectedEvent {
  uint32_t assoc_time_ms{0};
  int8_t   rssi{0};
  uint16_t v_post_rf_mv{0};
  int16_t  v_max_dip_mv{0};
};

/**
 * Emitted when the running image is sealed VALID (end of the OTA probation).
 * reason: "probation_passed" (30 s, connected) | "ota_started" (an update began while on trial; sealed first so the update
 * can never strand the unverified image) | "router_absent" | "credentials_changed" (Wi-Fi gate at the 300 s ceiling).
 * wifi_gate: the Wi-Fi gate verdict at the seal ("connected", "no_evidence", ...); see wifi_gate.h.
 */
struct StabilityQualifiedEvent {
  uint32_t uptime_ms{0};
  FixedText<8> active_slot{event_defaults::SLOT_OTA_0};
  FixedText<24> reason{"probation_passed"};
  FixedText<24> wifi_gate{};
};

/**
 * Emitted when physical board silicon hardware is newer than firmware table.
 * newest_known: the newest board revision this firmware has a profile for (the board runs on it); detected: the board's own.
 */
struct ProfileMismatchEvent {
  FixedText<16> newest_known{event_defaults::UNKNOWN};
  FixedText<16> detected{event_defaults::UNKNOWN};

  bool operator==(const ProfileMismatchEvent &other) const {
    auto streq = [](const char *a, const char *b) {
      if (a == b) return true;
      if (a != nullptr && b != nullptr) return strcmp(a, b) == 0;
      return false;
    };
    return streq(this->newest_known, other.newest_known) && streq(this->detected, other.detected);
  }
  bool operator!=(const ProfileMismatchEvent &other) const {
    return !(*this == other);
  }
};

/**
 * Emitted when newly flashed firmware boots into a trial probation window.
 */
struct OtaTrialStartedEvent {
  FixedText<8> slot{event_defaults::SLOT_OTA_1};
  FixedText<24> version{event_defaults::UNKNOWN};
  uint16_t    probation_s{30};
  uint32_t    boot_count{1};
};

/**
 * Emitted when committed image crashes 3+ times and enters Safe Recovery mode.
 */
struct SafeRecoveryEnteredEvent {
  FixedText<8> slot{event_defaults::SLOT_OTA_0};
  uint32_t    unstable_boots{3};
  FixedText<24> reset_reason{event_defaults::BOOTLOOP_DETECTED};
  bool        bus_suppressed{true};
  bool        hvac_disabled{true};  // the HVAC library is not running (mark_failed in setup): the air conditioner is not controlled
};

/**
 * Emitted when firmware in Safe Recovery qualifies stability and clears recovery mode.
 */
struct SafeRecoveryClearedEvent {
  FixedText<8> slot{event_defaults::SLOT_OTA_0};
  uint32_t    uptime_s{30};
};

/**
 * Emitted when user initiates a safe partition switch via API.
 */
struct OtaSlotSwapInitiatedEvent {
  const char *from_slot{event_defaults::SLOT_OTA_0};
  const char *target_slot{event_defaults::SLOT_OTA_1};
  const char *target_version{event_defaults::UNKNOWN};
};

/**
 * Emitted when a user-requested slot swap (rollback_boot_slot) is refused and nothing was changed.
 * reason: "trial_active" (the running image is still on OTA probation) | "inactive_slot_invalid" (pre-flight failed)
 *       | "image_verify_failed" (the headers looked fine but the full image check inside esp_ota_set_boot_partition()
 *         failed, e.g. a half-written slot after an interrupted OTA; the slot is then reported as `invalid`)
 * It always follows `ota_slot_swap_initiated` when the swap fails after that event was sent, so a client waiting for the
 * reboot must treat it as the end of the attempt.
 */
struct SlotSwapRefusedEvent {
  FixedText<24> reason{"trial_active"};
};

/**
 * Emitted when a freshly written OTA image is refused (not an OpenHVAC image: no descriptor, wrong project or corrupt)
 * and the boot partition is reverted to the running slot before the reboot. A different HVAC brand is NOT a rejection.
 * reason: "no_descriptor" | "invalid_image"; found_brand is informational
 */
struct OtaRejectedEvent {
  FixedText<24> reason{event_defaults::UNKNOWN};
  FixedText<16> found_brand{event_defaults::UNKNOWN};
  FixedText<16> running_brand{event_defaults::UNKNOWN};
  bool after_reboot{false};  // true when this is the re-send after the reboot that followed the rejection
};

/**
 * Emitted when an OTA transfer fails (ESPHome OTA state listener, OTA_ERROR; covers Home Assistant, CLI and web OTA).
 * Immediate and fire-and-forget: the failure usually kills the connection, so the live event may be lost.
 * stage: "auth" | "prepare" | "write" | "verify" | "finish" | "unknown" (see ota_failure.h for the mapping from the
 *        ESPHome OTAResponseTypes error byte, which is all the listener gets)
 * reason: short snake_case code of that error byte ("flash_write", "md5_mismatch", ...)
 * progress_pct: the last transfer percentage the listener saw (0..100); only when a transfer had started.
 */
struct OtaFailedEvent {
  FixedText<12> stage{event_defaults::UNKNOWN};
  FixedText<24> reason{event_defaults::UNKNOWN};
  uint8_t progress_pct{0};
  bool has_progress{false};
};

/**
 * Emitted when the effective HVAC recipe changed (or, for brand_switch, a saved recipe of another brand was discarded).
 * source: "service" (apply_hvac_recipe) | "reset" (reset_hvac_config) | "brand_switch" (the image commit erased a saved
 *         recipe of the previous brand; the effective recipe does not change).
 * The state is the effective recipe AFTER the change; persisted says the NVS write / erase succeeded.
 * service / reset are immediate; brand_switch is latched until Home Assistant connects.
 */
struct RecipeChangedEvent {
  FixedText<16> source{"service"};
  FixedText<16> brand{};   // the RUNNING brand (for brand_switch the erased recipe belonged to the previous brand: device_boot `from_brand`)
  FixedText<24> recipe{};  // "" on the compiled base
  FixedText<12> recipe_src{"compiled"};
  uint8_t recipe_ovr{0};
  uint8_t uart_cfg{0};
  uint32_t baud{9600};
  bool persisted{true};
};

/** Emitted when TelemetryStreamer::set_verbose_debug changed the value (never for a repeated value). */
struct VerboseDebugChangedEvent {
  bool enabled{false};
};

/**
 * Emitted as the answer to complete_setup and factory_reset (WP-SETUP-1). Immediate, checked delivery; an acknowledgement,
 * not the source of truth (the next device_boot carries setup_state).
 * state: "virgin" | "configured" (the state AFTER the call)
 * source: "complete" | "reset_setup" | "reset_full"
 * changed: the state changed (complete: virgin -> configured; a reset: always true once the flag erase succeeded)
 * persisted: every NVS step of the call succeeded (false: the unit stayed as it was from the failed step on)
 */
struct SetupStateChangedEvent {
  FixedText<12> state{"virgin"};
  FixedText<16> source{"complete"};
  bool changed{false};
  bool persisted{true};
};

/**
 * Emitted once per trial when PROBATION_MS passed without a commit (only a Wi-Fi connection commits before the ceiling).
 * reason: "wifi_waiting"; wifi_gate: the Wi-Fi gate verdict at that moment; ceiling_s: when the Wi-Fi gate decides.
 * Latched until Home Assistant connects and dropped when the image is sealed or rolled back (never sent after a commit).
 */
struct TrialExtendedEvent {
  FixedText<8> slot{event_defaults::SLOT_OTA_1};
  FixedText<16> reason{"wifi_waiting"};
  FixedText<24> wifi_gate{};
  uint16_t ceiling_s{300};
};

// ==============================================================================
// 3. Domain Event Payload Serializers (Wire Formatter)
// ==============================================================================
// Each event writes its own keys into the dispatcher's shared EventPayload (see kv_payload.h). The two common keys (mac,
// event) are put by EventDispatcher::emit() first. `device_boot` is written by BootReporter::fill_device_boot() from the
// shared field groups (modules/telemetry/field_groups.h); recipe_changed shares write_recipe_state with the telemetry
// slices.
// One put per line and `if (...) {` blocks for conditional keys: tests/test_ha_contract.py reads this section.

inline void populate_event_payload(const OtaRollbackEvent &e, EventPayload &data) {
  data.put(event_keys::FAILED_SLOT, (!e.failed_slot.empty()) ? e.failed_slot.c_str() : event_defaults::SLOT_OTA_1);
  data.put(event_keys::FAILED_VER, (!e.failed_ver.empty()) ? e.failed_ver.c_str() : event_defaults::UNKNOWN);
  data.put(event_keys::REVERTED_SLOT, (!e.reverted_slot.empty()) ? e.reverted_slot.c_str() : event_defaults::SLOT_OTA_0);
  data.put(event_keys::REASON, (!e.reason.empty()) ? e.reason.c_str() : event_defaults::BOOTLOOP_DETECTED);
  data.put(event_keys::ROLLBACK_COUNT, e.rollback_count);
}

inline void populate_event_payload(const StabilityQualifiedEvent &e, EventPayload &data) {
  data.put(event_keys::SLOT, (!e.active_slot.empty()) ? e.active_slot.c_str() : event_defaults::SLOT_OTA_0);
  data.put(event_keys::UPTIME_S, e.uptime_ms / 1000);
  data.put(event_keys::REASON, (!e.reason.empty()) ? e.reason.c_str() : "probation_passed");
  if (!e.wifi_gate.empty()) {
    data.put(event_keys::WIFI_GATE, e.wifi_gate.c_str());
  }
}

inline void populate_event_payload(const SlotSwapRefusedEvent &e, EventPayload &data) {
  data.put(event_keys::REASON, (!e.reason.empty()) ? e.reason.c_str() : event_defaults::UNKNOWN);
}

inline void populate_event_payload(const ProfileMismatchEvent &e, EventPayload &data) {
  data.put(event_keys::NEWEST_KNOWN, (!e.newest_known.empty()) ? e.newest_known.c_str() : event_defaults::UNKNOWN);
  data.put(event_keys::DETECTED, (!e.detected.empty()) ? e.detected.c_str() : event_defaults::UNKNOWN);
}

inline void populate_event_payload(const PowerFaultEvent &e, EventPayload &data) {
  data.put(event_keys::DIP_MV, e.dip_mv);
  data.put(event_keys::SUPPLY_MV, e.supply_mv);
  if (e.reason != nullptr && e.reason[0] != '\0') {
    data.put(event_keys::REASON, e.reason);
  }
}

inline void populate_event_payload(const OtaTrialStartedEvent &e, EventPayload &data) {
  data.put(event_keys::SLOT, (!e.slot.empty()) ? e.slot.c_str() : event_defaults::SLOT_OTA_1);
  data.put(event_keys::VERSION, (!e.version.empty()) ? e.version.c_str() : event_defaults::UNKNOWN);
  data.put(event_keys::PROBATION_S, static_cast<uint32_t>(e.probation_s));
  data.put(event_keys::BOOT_COUNT, e.boot_count);
}

inline void populate_event_payload(const SafeRecoveryEnteredEvent &e, EventPayload &data) {
  data.put(event_keys::SLOT, (!e.slot.empty()) ? e.slot.c_str() : event_defaults::SLOT_OTA_0);
  data.put(event_keys::UNSTABLE_BOOTS, e.unstable_boots);
  data.put(event_keys::RESET_REASON, (!e.reset_reason.empty()) ? e.reset_reason.c_str() : event_defaults::BOOTLOOP_DETECTED);
  data.put(event_keys::BUS_SUPPRESSED, e.bus_suppressed);
  data.put(event_keys::HVAC_DISABLED, e.hvac_disabled);
}

inline void populate_event_payload(const SafeRecoveryClearedEvent &e, EventPayload &data) {
  data.put(event_keys::SLOT, (!e.slot.empty()) ? e.slot.c_str() : event_defaults::SLOT_OTA_0);
  data.put(event_keys::UPTIME_S, e.uptime_s);
}

inline void populate_event_payload(const OtaRejectedEvent &e, EventPayload &data) {
  data.put(event_keys::REASON, (!e.reason.empty()) ? e.reason.c_str() : event_defaults::UNKNOWN);
  data.put(event_keys::FOUND_BRAND, (!e.found_brand.empty()) ? e.found_brand.c_str() : event_defaults::UNKNOWN);
  data.put(event_keys::RUNNING_BRAND, (!e.running_brand.empty()) ? e.running_brand.c_str() : event_defaults::UNKNOWN);
  data.put(event_keys::AFTER_REBOOT, e.after_reboot);
}

inline void populate_event_payload(const OtaFailedEvent &e, EventPayload &data) {
  data.put(event_keys::STAGE, (!e.stage.empty()) ? e.stage.c_str() : event_defaults::UNKNOWN);
  data.put(event_keys::REASON, (!e.reason.empty()) ? e.reason.c_str() : event_defaults::UNKNOWN);
  if (e.has_progress) {
    data.put(event_keys::PROGRESS_PCT, e.progress_pct);
  }
}

inline void populate_event_payload(const OtaSlotSwapInitiatedEvent &e, EventPayload &data) {
  data.put(event_keys::FROM_SLOT, (e.from_slot && e.from_slot[0]) ? e.from_slot : event_defaults::SLOT_OTA_0);
  data.put(event_keys::TARGET_SLOT, (e.target_slot && e.target_slot[0]) ? e.target_slot : event_defaults::SLOT_OTA_1);
  data.put(event_keys::TARGET_VERSION, (e.target_version && e.target_version[0]) ? e.target_version : event_defaults::UNKNOWN);
}

inline void populate_event_payload(const BusStatusEvent &e, EventPayload &data) {
  data.put(event_keys::STATUS, e.status);
  data.put(event_keys::PREVIOUS, e.previous);
  data.put(event_keys::HVAC_ONLINE, e.hvac_online);
  data.put(event_keys::LATENCY_MS, e.latency_ms);
  if (e.reason != nullptr && e.reason[0] != '\0') {
    data.put(event_keys::REASON, e.reason);
  }
}

inline void populate_event_payload(const RecipeChangedEvent &e, EventPayload &data) {
  data.put(event_keys::SOURCE, e.source.c_str());
  data.put(event_keys::BRAND, (!e.brand.empty()) ? e.brand.c_str() : event_defaults::UNKNOWN);
  write_recipe_state({e.recipe.c_str(), e.recipe_src.c_str(), e.recipe_ovr, e.uart_cfg, e.baud}, data);
  data.put(event_keys::PERSISTED, e.persisted);
}

inline void populate_event_payload(const TrialExtendedEvent &e, EventPayload &data) {
  data.put(event_keys::SLOT, (!e.slot.empty()) ? e.slot.c_str() : event_defaults::SLOT_OTA_1);
  data.put(event_keys::REASON, (!e.reason.empty()) ? e.reason.c_str() : "wifi_waiting");
  data.put(event_keys::WIFI_GATE, (!e.wifi_gate.empty()) ? e.wifi_gate.c_str() : "no_evidence");
  data.put(event_keys::CEILING_S, e.ceiling_s);
}

inline void populate_event_payload(const VerboseDebugChangedEvent &e, EventPayload &data) {
  data.put(event_keys::ENABLED, e.enabled);
}

inline void populate_event_payload(const SetupStateChangedEvent &e, EventPayload &data) {
  data.put(event_keys::STATE, (!e.state.empty()) ? e.state.c_str() : "virgin");
  data.put(event_keys::SOURCE, (!e.source.empty()) ? e.source.c_str() : "complete");
  data.put(event_keys::CHANGED, e.changed);
  data.put(event_keys::PERSISTED, e.persisted);
}

// ==============================================================================
// 4. Callback Handler Type Aliases
// ==============================================================================

// Idiomatic C++ functional delegates (used by Core coordinator & peer listeners)
using BusFrameCallback           = std::function<void(const BusFrameEvent &event)>;
using BusStatusCallback          = std::function<void(const BusStatusEvent &event)>;
using HvacOnlineCallback         = std::function<void(const HvacOnlineEvent &event)>;
using WifiConnectedCallback      = std::function<void(const WifiConnectedEvent &event)>;
using StabilityQualifiedCallback = std::function<void(const StabilityQualifiedEvent &event)>;
using SafeRecoveryClearedCallback = std::function<void(const char *slot, uint32_t uptime_s)>;

// Low-overhead C function pointer delegates (for zero-heap contexts / ISR / HAL)
using BusFrameCallbackFn         = void (*)(const BusFrameEvent &event, void *context);
using HvacOnlineCallbackFn       = void (*)(const HvacOnlineEvent &event, void *context);

}  // namespace openhvac_core
}  // namespace esphome
