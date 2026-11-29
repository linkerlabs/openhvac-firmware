#pragma once

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <string>
#include <map>
#include <functional>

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
  BUS_DISCONNECTED,
  BUS_CONNECTED,
  PROFILE_MISMATCH,
  OTA_REJECTED,
  FIRMWARE_CHANGED,
  RECIPE_CLEARED,
  OTA_FAILED,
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
    case OpenHvacEventType::BUS_DISCONNECTED:       return "bus_disconnected";
    case OpenHvacEventType::BUS_CONNECTED:          return "bus_connected";
    case OpenHvacEventType::PROFILE_MISMATCH:       return "profile_mismatch";
    case OpenHvacEventType::OTA_REJECTED:           return "ota_rejected";
    case OpenHvacEventType::FIRMWARE_CHANGED:       return "firmware_changed";
    case OpenHvacEventType::RECIPE_CLEARED:         return "recipe_cleared";
    case OpenHvacEventType::OTA_FAILED:             return "ota_failed";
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
static constexpr const char *EXPECTED          = "expected";
static constexpr const char *DETECTED          = "detected";
static constexpr const char *DIP_MV            = "dip_mv";
static constexpr const char *SUPPLY_MV         = "supply_mv";
static constexpr const char *POLARITY_INVERTED = "polarity_inverted";
static constexpr const char *BUS_STATUS        = "bus_status";
static constexpr const char *VERSION           = "version";
static constexpr const char *PROBATION_S       = "probation_s";
static constexpr const char *BOOT_COUNT        = "boot_count";
static constexpr const char *UNSTABLE_BOOTS    = "unstable_boots";
static constexpr const char *RESET_REASON      = "reset_reason";
static constexpr const char *BUS_SUPPRESSED    = "bus_suppressed";
static constexpr const char *FROM_SLOT         = "from_slot";
static constexpr const char *TARGET_SLOT       = "target_slot";
static constexpr const char *TARGET_VERSION    = "target_version";
static constexpr const char *FOUND_BRAND       = "found_brand";
static constexpr const char *RUNNING_BRAND     = "running_brand";
static constexpr const char *AFTER_REBOOT      = "after_reboot";
static constexpr const char *KIND              = "kind";
static constexpr const char *FROM_BRAND        = "from_brand";
static constexpr const char *FROM_VERSION      = "from_version";
static constexpr const char *FROM_COMMIT       = "from_commit";
static constexpr const char *FROM_SHA          = "from_sha";
static constexpr const char *BRAND             = "brand";
static constexpr const char *WIFI_GATE         = "wifi_gate";
static constexpr const char *STAGE             = "stage";
static constexpr const char *PROGRESS_PCT      = "progress_pct";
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
 * Emitted when HVAC bus link connectivity changes.
 */
struct BusLinkEvent {
  bool        is_connected{false};
  bool        polarity_inverted{false};
  const char *reason{event_defaults::ACTIVE};
  const char *bus_status{event_defaults::SYNCED};

  bool operator==(const BusLinkEvent &other) const {
    if (this->is_connected != other.is_connected ||
        this->polarity_inverted != other.polarity_inverted) {
      return false;
    }
    auto streq = [](const char *a, const char *b) {
      if (a == b) return true;
      if (a != nullptr && b != nullptr) return strcmp(a, b) == 0;
      return false;
    };
    return streq(this->reason, other.reason) && streq(this->bus_status, other.bus_status);
  }

  bool operator!=(const BusLinkEvent &other) const {
    return !(*this == other);
  }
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
 */
struct ProfileMismatchEvent {
  FixedText<16> expected{event_defaults::UNKNOWN};
  FixedText<16> detected{event_defaults::UNKNOWN};

  bool operator==(const ProfileMismatchEvent &other) const {
    auto streq = [](const char *a, const char *b) {
      if (a == b) return true;
      if (a != nullptr && b != nullptr) return strcmp(a, b) == 0;
      return false;
    };
    return streq(this->expected, other.expected) && streq(this->detected, other.detected);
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

// Entries a wire payload may hold for an event type, including the two common keys (mac, event). Most events fit in 8;
// an event type whose worst case is larger specialises this (never drop a documented key to make it fit).
template <typename T>
struct EventPayloadCapacity {
  static constexpr size_t value = 8;
};

/**
 * Emitted once per boot when the running firmware differs from the one that ran before (see classify_firmware_change).
 * Latched until Home Assistant connects. from_* are meaningful only when has_from (never for first_install).
 */
struct FirmwareChangedEvent {
  FixedText<16> kind{"none"};
  FixedText<16> from_brand{};
  FixedText<24> from_version{};
  FixedText<16> from_commit{};
  FixedText<17> from_sha{};  // 16 hex chars
  FixedText<8> slot{event_defaults::SLOT_OTA_0};
  bool has_from{false};
};
// Worst case: mac, event, kind, from_brand, from_version, from_commit, from_sha, slot = 8 entries (the default capacity).

/**
 * Emitted once, when the running image is committed (probation passed) and a saved HVAC recipe that belonged to another
 * brand was erased. Latched until Home Assistant connects. reason is always "brand_switch" today.
 */
struct RecipeClearedEvent {
  FixedText<16> brand{event_defaults::UNKNOWN};  // the brand that is running now
  FixedText<16> reason{"brand_switch"};
};

// ==============================================================================
// 3. Domain Event Payload Serializers (Wire Formatter)
// ==============================================================================

/**
 * @brief Zero-Allocation Fixed Stack Event Payload Container.
 *
 * Enforces compile-time bounded size and zero heap allocations for event formatting.
 */
template <size_t CAPACITY = 8>
struct StaticEventPayload;

template <size_t CAPACITY>
struct StaticEventPayload {
  struct Entry {
    const char *key{nullptr};
    char val[48]{0};
  };

  Entry entries[CAPACITY]{};
  size_t count{0};

  void put(const char *key, const char *val) {
    if (this->count < CAPACITY && key != nullptr) {
      this->entries[this->count].key = key;
      if (val != nullptr) {
        snprintf(this->entries[this->count].val, sizeof(this->entries[this->count].val), "%s", val);
      } else {
        this->entries[this->count].val[0] = '\0';
      }
      this->count++;
    }
  }

  void put(const char *key, int32_t val) {
    if (this->count < CAPACITY && key != nullptr) {
      this->entries[this->count].key = key;
      snprintf(this->entries[this->count].val, sizeof(this->entries[this->count].val), "%d", static_cast<int>(val));
      this->count++;
    }
  }

  void put(const char *key, uint32_t val) {
    if (this->count < CAPACITY && key != nullptr) {
      this->entries[this->count].key = key;
      snprintf(this->entries[this->count].val, sizeof(this->entries[this->count].val), "%u", static_cast<unsigned int>(val));
      this->count++;
    }
  }

  std::map<std::string, std::string> to_map() const {
    std::map<std::string, std::string> m;
    for (size_t i = 0; i < this->count; ++i) {
      if (this->entries[i].key != nullptr) {
        m[this->entries[i].key] = this->entries[i].val;
      }
    }
    return m;
  }
};

template <size_t N>
inline void populate_event_payload(const OtaRollbackEvent &e, StaticEventPayload<N> &data) {
  data.put(event_keys::FAILED_SLOT, (!e.failed_slot.empty()) ? e.failed_slot.c_str() : event_defaults::SLOT_OTA_1);
  data.put(event_keys::FAILED_VER, (!e.failed_ver.empty()) ? e.failed_ver.c_str() : event_defaults::UNKNOWN);
  data.put(event_keys::REVERTED_SLOT, (!e.reverted_slot.empty()) ? e.reverted_slot.c_str() : event_defaults::SLOT_OTA_0);
  data.put(event_keys::REASON, (!e.reason.empty()) ? e.reason.c_str() : event_defaults::BOOTLOOP_DETECTED);
  data.put(event_keys::ROLLBACK_COUNT, e.rollback_count);
}

template <size_t N>
inline void populate_event_payload(const StabilityQualifiedEvent &e, StaticEventPayload<N> &data) {
  data.put(event_keys::SLOT, (!e.active_slot.empty()) ? e.active_slot.c_str() : event_defaults::SLOT_OTA_0);
  data.put(event_keys::UPTIME_S, e.uptime_ms / 1000);
  data.put(event_keys::REASON, (!e.reason.empty()) ? e.reason.c_str() : "probation_passed");
  if (!e.wifi_gate.empty()) {
    data.put(event_keys::WIFI_GATE, e.wifi_gate.c_str());
  }
}

template <size_t N>
inline void populate_event_payload(const SlotSwapRefusedEvent &e, StaticEventPayload<N> &data) {
  data.put(event_keys::REASON, (!e.reason.empty()) ? e.reason.c_str() : event_defaults::UNKNOWN);
}

template <size_t N>
inline void populate_event_payload(const ProfileMismatchEvent &e, StaticEventPayload<N> &data) {
  data.put(event_keys::EXPECTED, (!e.expected.empty()) ? e.expected.c_str() : event_defaults::UNKNOWN);
  data.put(event_keys::DETECTED, (!e.detected.empty()) ? e.detected.c_str() : event_defaults::UNKNOWN);
}

template <size_t N>
inline void populate_event_payload(const PowerFaultEvent &e, StaticEventPayload<N> &data) {
  data.put(event_keys::DIP_MV, e.dip_mv);
  data.put(event_keys::SUPPLY_MV, e.supply_mv);
  if (e.reason != nullptr && e.reason[0] != '\0') {
    data.put(event_keys::REASON, e.reason);
  }
}

template <size_t N>
inline void populate_event_payload(const BusLinkEvent &e, StaticEventPayload<N> &data) {
  data.put(event_keys::POLARITY_INVERTED, e.polarity_inverted ? event_defaults::BOOL_TRUE : event_defaults::BOOL_FALSE);
  data.put(event_keys::REASON, e.reason ? e.reason : "");
  if (e.bus_status != nullptr && e.bus_status[0] != '\0') {
    data.put(event_keys::BUS_STATUS, e.bus_status);
  }
}

template <size_t N>
inline void populate_event_payload(const OtaTrialStartedEvent &e, StaticEventPayload<N> &data) {
  data.put(event_keys::SLOT, (!e.slot.empty()) ? e.slot.c_str() : event_defaults::SLOT_OTA_1);
  data.put(event_keys::VERSION, (!e.version.empty()) ? e.version.c_str() : event_defaults::UNKNOWN);
  data.put(event_keys::PROBATION_S, static_cast<uint32_t>(e.probation_s));
  data.put(event_keys::BOOT_COUNT, e.boot_count);
}

template <size_t N>
inline void populate_event_payload(const SafeRecoveryEnteredEvent &e, StaticEventPayload<N> &data) {
  data.put(event_keys::SLOT, (!e.slot.empty()) ? e.slot.c_str() : event_defaults::SLOT_OTA_0);
  data.put(event_keys::UNSTABLE_BOOTS, e.unstable_boots);
  data.put(event_keys::RESET_REASON, (!e.reset_reason.empty()) ? e.reset_reason.c_str() : event_defaults::BOOTLOOP_DETECTED);
  data.put(event_keys::BUS_SUPPRESSED, e.bus_suppressed ? event_defaults::BOOL_TRUE : event_defaults::BOOL_FALSE);
}

template <size_t N>
inline void populate_event_payload(const SafeRecoveryClearedEvent &e, StaticEventPayload<N> &data) {
  data.put(event_keys::SLOT, (!e.slot.empty()) ? e.slot.c_str() : event_defaults::SLOT_OTA_0);
  data.put(event_keys::UPTIME_S, e.uptime_s);
}

template <size_t N>
inline void populate_event_payload(const OtaRejectedEvent &e, StaticEventPayload<N> &data) {
  data.put(event_keys::REASON, (!e.reason.empty()) ? e.reason.c_str() : event_defaults::UNKNOWN);
  data.put(event_keys::FOUND_BRAND, (!e.found_brand.empty()) ? e.found_brand.c_str() : event_defaults::UNKNOWN);
  data.put(event_keys::RUNNING_BRAND, (!e.running_brand.empty()) ? e.running_brand.c_str() : event_defaults::UNKNOWN);
  data.put(event_keys::AFTER_REBOOT, e.after_reboot ? event_defaults::BOOL_TRUE : event_defaults::BOOL_FALSE);
}

template <size_t N>
inline void populate_event_payload(const OtaFailedEvent &e, StaticEventPayload<N> &data) {
  data.put(event_keys::STAGE, (!e.stage.empty()) ? e.stage.c_str() : event_defaults::UNKNOWN);
  data.put(event_keys::REASON, (!e.reason.empty()) ? e.reason.c_str() : event_defaults::UNKNOWN);
  if (e.has_progress) {
    data.put(event_keys::PROGRESS_PCT, static_cast<uint32_t>(e.progress_pct));
  }
}

template <size_t N>
inline void populate_event_payload(const OtaSlotSwapInitiatedEvent &e, StaticEventPayload<N> &data) {
  data.put(event_keys::FROM_SLOT, (e.from_slot && e.from_slot[0]) ? e.from_slot : event_defaults::SLOT_OTA_0);
  data.put(event_keys::TARGET_SLOT, (e.target_slot && e.target_slot[0]) ? e.target_slot : event_defaults::SLOT_OTA_1);
  data.put(event_keys::TARGET_VERSION, (e.target_version && e.target_version[0]) ? e.target_version : event_defaults::UNKNOWN);
}

template <size_t N>
inline void populate_event_payload(const FirmwareChangedEvent &e, StaticEventPayload<N> &data) {
  data.put(event_keys::KIND, e.kind.c_str());
  if (e.has_from) {
    data.put(event_keys::FROM_BRAND, e.from_brand.c_str());
    data.put(event_keys::FROM_VERSION, e.from_version.c_str());
    data.put(event_keys::FROM_COMMIT, e.from_commit.c_str());
    data.put(event_keys::FROM_SHA, e.from_sha.c_str());
  }
  data.put(event_keys::SLOT, e.slot.c_str());
}

template <size_t N>
inline void populate_event_payload(const RecipeClearedEvent &e, StaticEventPayload<N> &data) {
  data.put(event_keys::BRAND, (!e.brand.empty()) ? e.brand.c_str() : event_defaults::UNKNOWN);
  data.put(event_keys::REASON, (!e.reason.empty()) ? e.reason.c_str() : event_defaults::UNKNOWN);
}

inline void populate_event_payload(const OtaRollbackEvent &e, std::map<std::string, std::string> &data) {
  data[event_keys::FAILED_SLOT] = (!e.failed_slot.empty()) ? e.failed_slot.c_str() : event_defaults::SLOT_OTA_1;
  data[event_keys::FAILED_VER] = (!e.failed_ver.empty()) ? e.failed_ver.c_str() : event_defaults::UNKNOWN;
  data[event_keys::REVERTED_SLOT] = (!e.reverted_slot.empty()) ? e.reverted_slot.c_str() : event_defaults::SLOT_OTA_0;
  data[event_keys::REASON] = (!e.reason.empty()) ? e.reason.c_str() : event_defaults::BOOTLOOP_DETECTED;
  data[event_keys::ROLLBACK_COUNT] = std::to_string(e.rollback_count);
}

inline void populate_event_payload(const StabilityQualifiedEvent &e, std::map<std::string, std::string> &data) {
  data[event_keys::SLOT] = (!e.active_slot.empty()) ? e.active_slot.c_str() : event_defaults::SLOT_OTA_0;
  data[event_keys::UPTIME_S] = std::to_string(e.uptime_ms / 1000);
  data[event_keys::REASON] = (!e.reason.empty()) ? e.reason.c_str() : "probation_passed";
  if (!e.wifi_gate.empty()) {
    data[event_keys::WIFI_GATE] = e.wifi_gate.c_str();
  }
}

inline void populate_event_payload(const SlotSwapRefusedEvent &e, std::map<std::string, std::string> &data) {
  data[event_keys::REASON] = (!e.reason.empty()) ? e.reason.c_str() : event_defaults::UNKNOWN;
}

inline void populate_event_payload(const ProfileMismatchEvent &e, std::map<std::string, std::string> &data) {
  data[event_keys::EXPECTED] = (!e.expected.empty()) ? e.expected.c_str() : event_defaults::UNKNOWN;
  data[event_keys::DETECTED] = (!e.detected.empty()) ? e.detected.c_str() : event_defaults::UNKNOWN;
}

inline void populate_event_payload(const PowerFaultEvent &e, std::map<std::string, std::string> &data) {
  data[event_keys::DIP_MV] = std::to_string(e.dip_mv);
  data[event_keys::SUPPLY_MV] = std::to_string(e.supply_mv);
  if (e.reason != nullptr && e.reason[0] != '\0') {
    data[event_keys::REASON] = e.reason;
  }
}

inline void populate_event_payload(const BusLinkEvent &e, std::map<std::string, std::string> &data) {
  data[event_keys::POLARITY_INVERTED] = e.polarity_inverted ? event_defaults::BOOL_TRUE : event_defaults::BOOL_FALSE;
  data[event_keys::REASON] = e.reason ? e.reason : "";
  if (e.bus_status != nullptr && e.bus_status[0] != '\0') {
    data[event_keys::BUS_STATUS] = e.bus_status;
  }
}

inline void populate_event_payload(const OtaTrialStartedEvent &e, std::map<std::string, std::string> &data) {
  data[event_keys::SLOT] = (!e.slot.empty()) ? e.slot.c_str() : event_defaults::SLOT_OTA_1;
  data[event_keys::VERSION] = (!e.version.empty()) ? e.version.c_str() : event_defaults::UNKNOWN;
  data[event_keys::PROBATION_S] = std::to_string(e.probation_s);
  data[event_keys::BOOT_COUNT] = std::to_string(e.boot_count);
}

inline void populate_event_payload(const SafeRecoveryEnteredEvent &e, std::map<std::string, std::string> &data) {
  data[event_keys::SLOT] = (!e.slot.empty()) ? e.slot.c_str() : event_defaults::SLOT_OTA_0;
  data[event_keys::UNSTABLE_BOOTS] = std::to_string(e.unstable_boots);
  data[event_keys::RESET_REASON] = (!e.reset_reason.empty()) ? e.reset_reason.c_str() : event_defaults::BOOTLOOP_DETECTED;
  data[event_keys::BUS_SUPPRESSED] = e.bus_suppressed ? event_defaults::BOOL_TRUE : event_defaults::BOOL_FALSE;
}

inline void populate_event_payload(const SafeRecoveryClearedEvent &e, std::map<std::string, std::string> &data) {
  data[event_keys::SLOT] = (!e.slot.empty()) ? e.slot.c_str() : event_defaults::SLOT_OTA_0;
  data[event_keys::UPTIME_S] = std::to_string(e.uptime_s);
}

inline void populate_event_payload(const OtaRejectedEvent &e, std::map<std::string, std::string> &data) {
  data[event_keys::REASON] = (!e.reason.empty()) ? e.reason.c_str() : event_defaults::UNKNOWN;
  data[event_keys::FOUND_BRAND] = (!e.found_brand.empty()) ? e.found_brand.c_str() : event_defaults::UNKNOWN;
  data[event_keys::RUNNING_BRAND] = (!e.running_brand.empty()) ? e.running_brand.c_str() : event_defaults::UNKNOWN;
  data[event_keys::AFTER_REBOOT] = e.after_reboot ? event_defaults::BOOL_TRUE : event_defaults::BOOL_FALSE;
}

inline void populate_event_payload(const OtaFailedEvent &e, std::map<std::string, std::string> &data) {
  data[event_keys::STAGE] = (!e.stage.empty()) ? e.stage.c_str() : event_defaults::UNKNOWN;
  data[event_keys::REASON] = (!e.reason.empty()) ? e.reason.c_str() : event_defaults::UNKNOWN;
  if (e.has_progress) {
    data[event_keys::PROGRESS_PCT] = std::to_string(e.progress_pct);
  }
}

inline void populate_event_payload(const OtaSlotSwapInitiatedEvent &e, std::map<std::string, std::string> &data) {
  data[event_keys::FROM_SLOT] = (e.from_slot && e.from_slot[0]) ? e.from_slot : event_defaults::SLOT_OTA_0;
  data[event_keys::TARGET_SLOT] = (e.target_slot && e.target_slot[0]) ? e.target_slot : event_defaults::SLOT_OTA_1;
  data[event_keys::TARGET_VERSION] = (e.target_version && e.target_version[0]) ? e.target_version : event_defaults::UNKNOWN;
}

inline void populate_event_payload(const FirmwareChangedEvent &e, std::map<std::string, std::string> &data) {
  data[event_keys::KIND] = e.kind.c_str();
  if (e.has_from) {
    data[event_keys::FROM_BRAND] = e.from_brand.c_str();
    data[event_keys::FROM_VERSION] = e.from_version.c_str();
    data[event_keys::FROM_COMMIT] = e.from_commit.c_str();
    data[event_keys::FROM_SHA] = e.from_sha.c_str();
  }
  data[event_keys::SLOT] = e.slot.c_str();
}

inline void populate_event_payload(const RecipeClearedEvent &e, std::map<std::string, std::string> &data) {
  data[event_keys::BRAND] = (!e.brand.empty()) ? e.brand.c_str() : event_defaults::UNKNOWN;
  data[event_keys::REASON] = (!e.reason.empty()) ? e.reason.c_str() : event_defaults::UNKNOWN;
}

// ==============================================================================
// 4. Callback Handler Type Aliases
// ==============================================================================

// Idiomatic C++ functional delegates (used by Core coordinator & peer listeners)
using BusFrameCallback           = std::function<void(const BusFrameEvent &event)>;
using BusLinkCallback            = std::function<void(const BusLinkEvent &event)>;
using HvacOnlineCallback         = std::function<void(const HvacOnlineEvent &event)>;
using WifiConnectedCallback      = std::function<void(const WifiConnectedEvent &event)>;
using StabilityQualifiedCallback = std::function<void(const StabilityQualifiedEvent &event)>;
using SafeRecoveryClearedCallback = std::function<void(const char *slot, uint32_t uptime_s)>;

// Low-overhead C function pointer delegates (for zero-heap contexts / ISR / HAL)
using BusFrameCallbackFn         = void (*)(const BusFrameEvent &event, void *context);
using HvacOnlineCallbackFn       = void (*)(const HvacOnlineEvent &event, void *context);

}  // namespace openhvac_core
}  // namespace esphome
