#pragma once

// Setup state (WP-SETUP-1, docs/indepth/setup_state_wp_setup1.md): one durable, ADVISORY bit that tells Home Assistant whether
// the onboarding of this unit already happened. It never gates the HVAC driver, the UART or Wi-Fi.
//
// Storage is the positive state: NVS namespace "ohv_setup", key "done" (u8) equal to SETUP_DONE_MAGIC means SET_UP; anything
// else (namespace or key absent, another value, NVS unreadable) means VIRGIN, so a fresh or erased NVS is virgin and every
// failure fails to virgin. The key is written exactly once, by complete(); the factory reset only erases it.
//
// The namespace is deliberately NOT "hvac_cfg": reset_hvac_config and the brand-switch commit run nvs_erase_all on that one.

#include <cstddef>
#include <cstdint>

#ifdef USE_ESP32
#include <nvs.h>
#include <nvs_flash.h>
#endif

namespace esphome {
namespace openhvac_core {

// SET_UP, not CONFIGURED: with API encryption the build defines a global -DCONFIGURED macro (crypto library).
enum class SetupState : uint8_t { VIRGIN = 0, SET_UP = 1 };

// Why the state changed (the `source` of the setup_state_changed event).
enum class SetupChangeSource : uint8_t { COMPLETE, RESET_SETUP, RESET_FULL };

enum class FactoryResetScope : uint8_t { SETUP, FULL, INVALID };

static constexpr uint8_t SETUP_DONE_MAGIC = 0xA5u;
static constexpr const char *FACTORY_RESET_CONFIRM_TOKEN = "FACTORY_RESET";

// ---------------------------------------------------------------------------
// Pure helpers (host-testable, no NVS)
// ---------------------------------------------------------------------------

// read_ok && value == SETUP_DONE_MAGIC -> SET_UP; everything else -> VIRGIN.
inline SetupState setup_state_from_record(bool read_ok, uint8_t value) {
  return (read_ok && value == SETUP_DONE_MAGIC) ? SetupState::SET_UP : SetupState::VIRGIN;
}

inline const char *setup_state_name(SetupState s) { return s == SetupState::SET_UP ? "configured" : "virgin"; }

inline const char *setup_source_name(SetupChangeSource s) {
  switch (s) {
    case SetupChangeSource::COMPLETE:
      return "complete";
    case SetupChangeSource::RESET_SETUP:
      return "reset_setup";
    case SetupChangeSource::RESET_FULL:
      return "reset_full";
  }
  return "complete";
}

// Exact match of the confirmation token (null, empty, lower case, trailing space: all refused).
bool is_factory_reset_confirmed(const char *confirm);

// Exact "setup" or "full"; anything else (null, empty, upper case, "all") is INVALID. There is no default scope.
FactoryResetScope parse_factory_reset_scope(const char *scope);

// Why a factory_reset call was refused (the call then only logs; nothing is erased).
enum class FactoryResetRefusal : uint8_t { NONE, BAD_CONFIRM, BAD_SCOPE, OTA_TRIAL };

// The three guards in their fixed order: confirmation token, scope, and (scope FULL only) no OTA probation. On NONE `scope_out` is
// the parsed scope. A scope SETUP is allowed during a trial: it touches no Wi-Fi, like apply_hvac_recipe.
FactoryResetRefusal check_factory_reset_request(const char *confirm, const char *scope_text, bool ota_trial_active,
                                                FactoryResetScope &scope_out);
const char *factory_reset_refusal_text(FactoryResetRefusal r);

// ESPHome keeps its preferences (the saved Wi-Fi among them) in this NVS namespace (verified for ESPHome 2026.10.2:
// esp32/preferences.cpp opens "esphome"). Re-check on every ESPHome bump.
static constexpr const char *ESPHOME_PREFS_NAMESPACE = "esphome";

// Erases every key of one NVS namespace (open, nvs_erase_all, commit). False on failure and on host builds.
// Never touches another namespace and never calls nvs_flash_erase().
bool nvs_erase_namespace(const char *ns);

// ---------------------------------------------------------------------------
// Seams (host tests replace them; the NVS-backed versions are USE_ESP32 code)
// ---------------------------------------------------------------------------

class SetupStore {
 public:
  virtual ~SetupStore() = default;
  virtual bool read(uint8_t &value) = 0;   // false: key absent or NVS unreadable
  virtual bool write(uint8_t value) = 0;   // true only when the value was committed
  virtual bool erase() = 0;                // true when the key is gone afterwards (an absent key counts as erased)
};

// The two erases of a reset that belong to other domains. The flag itself is erased through the SetupStore.
class ResetSink {
 public:
  virtual ~ResetSink() = default;
  virtual bool erase_hvac_cfg() = 0;       // the recipe: BusMonitor::reset_config() (also applies the compiled base live)
  virtual bool erase_esphome_prefs() = 0;  // the "esphome" NVS namespace: saved Wi-Fi and the other ESPHome preferences
};

struct SetupCompleteResult {
  bool changed{false};    // true only on the VIRGIN -> SET_UP transition
  bool persisted{true};   // false when the NVS write failed (the state then stays VIRGIN)
  SetupState state{SetupState::VIRGIN};
};

struct FactoryResetResult {
  bool ok{false};          // every step of the plan succeeded
  bool flag_erased{false}; // step 1 succeeded: the unit is virgin from here on, even when a later step failed
  FactoryResetScope scope{FactoryResetScope::INVALID};
  SetupState state{SetupState::VIRGIN};
};

class SetupStateManager {
 public:
  static constexpr const char *NAMESPACE = "ohv_setup";
  static constexpr const char *KEY_DONE = "done";

  // NVS-backed store (namespace "ohv_setup", key "done"); a no-op on host builds.
  static SetupStore &nvs_store();

  // Tests inject a store; nullptr restores the NVS-backed one.
  void set_store(SetupStore *store) { this->store_ = store; }

  // Reads the key once and caches the state (the key is read nowhere else).
  void setup();
  SetupState get_state() const { return this->state_; }

  // VIRGIN -> SET_UP: one write. Already SET_UP: no write at all.
  SetupCompleteResult complete();

  // The ordered plan (the caller already checked the guards): flag first, then the recipe, then (FULL only) Wi-Fi last.
  // Stops at the first failed step. The cached state becomes VIRGIN as soon as the flag is erased.
  FactoryResetResult factory_reset(FactoryResetScope scope, ResetSink &sink);

 private:
  SetupStore &store() { return this->store_ != nullptr ? *this->store_ : nvs_store(); }

  SetupStore *store_{nullptr};
  SetupState state_{SetupState::VIRGIN};
};

}  // namespace openhvac_core
}  // namespace esphome
