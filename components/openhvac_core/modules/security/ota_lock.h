#pragma once
// ==============================================================================
// OTA lock policy (port 3232): plain uploads are accepted only while Home Assistant has set no API key.
// ESPHome offers encryption once a key exists but keeps accepting plain uploads. The one thing it refuses a plain client on
// is a password, which encrypted clients skip. So "locked" means: a random password that nobody knows and nothing stores.
// Pure logic (tests/cpp/test_ota_lock.cpp); the ESPHome calls are in security_glue.cpp.
// ==============================================================================

namespace esphome {
namespace openhvac_core {

enum class OtaLockAction : unsigned char {
  NONE,          // keep the current password
  OPEN,          // clear the password: plain uploads accepted
  NEW_PASSWORD,  // set a fresh random password: plain uploads refused
};

class OtaLock {
 public:
  // key_known: the API server has loaded its saved key. Until then the unit may be keyed, so it stays locked.
  // fresh: replace the password even when already locked (the first one is drawn before the radio feeds the hardware RNG).
  OtaLockAction update(bool key_known, bool has_key, bool fresh) {
    const bool lock = !key_known || has_key;
    if (!lock) {
      if (!this->locked_) return OtaLockAction::NONE;
      this->locked_ = false;
      return OtaLockAction::OPEN;
    }
    if (this->locked_ && !fresh) return OtaLockAction::NONE;
    this->locked_ = true;
    return OtaLockAction::NEW_PASSWORD;
  }
  bool is_locked() const { return this->locked_; }

 private:
  bool locked_{false};  // matches ESPHome's initial state: no password
};

}  // namespace openhvac_core
}  // namespace esphome
