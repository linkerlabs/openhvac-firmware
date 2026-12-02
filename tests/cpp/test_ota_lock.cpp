#include "framework/test_framework.h"
#include "../../components/openhvac_core/modules/security/ota_lock.h"

using namespace esphome::openhvac_core;

TEST_CASE(ota_lock_stays_closed_until_the_saved_key_is_known) {
  OtaLock lock;
  CHECK(lock.update(false, false, false) == OtaLockAction::NEW_PASSWORD);  // setup(): the key is not loaded yet
  CHECK(lock.is_locked());
  CHECK(lock.update(false, false, false) == OtaLockAction::NONE);
}

TEST_CASE(ota_lock_opens_only_without_a_key) {
  OtaLock lock;
  lock.update(false, false, false);
  CHECK(lock.update(true, false, true) == OtaLockAction::OPEN);
  CHECK_FALSE(lock.is_locked());
  CHECK(lock.update(true, false, false) == OtaLockAction::NONE);
}

TEST_CASE(ota_lock_keyed_unit_stays_locked_and_refreshes_the_password_on_request) {
  OtaLock lock;
  lock.update(false, false, false);
  CHECK(lock.update(true, true, true) == OtaLockAction::NEW_PASSWORD);
  CHECK(lock.update(true, true, false) == OtaLockAction::NONE);
  CHECK(lock.is_locked());
}

TEST_CASE(ota_lock_follows_a_key_set_or_removed_while_running) {
  OtaLock lock;
  lock.update(false, false, false);
  lock.update(true, false, true);
  CHECK(lock.update(true, true, false) == OtaLockAction::NEW_PASSWORD);
  CHECK(lock.update(true, false, false) == OtaLockAction::OPEN);
}
