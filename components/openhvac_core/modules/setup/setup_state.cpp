#include "setup_state.h"
#include "esphome/core/log.h"
#include <cstring>

namespace esphome {
namespace openhvac_core {

static const char *const TAG = "openhvac_setup";

bool is_factory_reset_confirmed(const char *confirm) {
  return confirm != nullptr && strcmp(confirm, FACTORY_RESET_CONFIRM_TOKEN) == 0;
}

FactoryResetScope parse_factory_reset_scope(const char *scope) {
  if (scope == nullptr) {
    return FactoryResetScope::INVALID;
  }
  if (strcmp(scope, "setup") == 0) {
    return FactoryResetScope::SETUP;
  }
  if (strcmp(scope, "full") == 0) {
    return FactoryResetScope::FULL;
  }
  return FactoryResetScope::INVALID;
}

FactoryResetRefusal check_factory_reset_request(const char *confirm, const char *scope_text, bool ota_trial_active,
                                                FactoryResetScope &scope_out) {
  scope_out = FactoryResetScope::INVALID;
  if (!is_factory_reset_confirmed(confirm)) {
    return FactoryResetRefusal::BAD_CONFIRM;
  }
  const FactoryResetScope scope = parse_factory_reset_scope(scope_text);
  if (scope == FactoryResetScope::INVALID) {
    return FactoryResetRefusal::BAD_SCOPE;
  }
  if (scope == FactoryResetScope::FULL && ota_trial_active) {
    return FactoryResetRefusal::OTA_TRIAL;  // erasing Wi-Fi during a trial would corrupt the Wi-Fi gate verdict
  }
  scope_out = scope;
  return FactoryResetRefusal::NONE;
}

const char *factory_reset_refusal_text(FactoryResetRefusal r) {
  switch (r) {
    case FactoryResetRefusal::NONE:
      return "none";
    case FactoryResetRefusal::BAD_CONFIRM:
      return "confirm token does not match";
    case FactoryResetRefusal::BAD_SCOPE:
      return "scope must be 'setup' or 'full'";
    case FactoryResetRefusal::OTA_TRIAL:
      return "scope 'full' is refused while the running image is on OTA probation";
  }
  return "unknown";
}

bool nvs_erase_namespace(const char *ns) {
#ifdef USE_ESP32
  nvs_handle_t handle;
  if (nvs_open(ns, NVS_READWRITE, &handle) != ESP_OK) {
    ESP_LOGE(TAG, "Cannot open NVS namespace '%s' for erasing", ns);
    return false;
  }
  esp_err_t err = nvs_erase_all(handle);
  if (err == ESP_OK) {
    err = nvs_commit(handle);
  }
  nvs_close(handle);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to erase NVS namespace '%s' (err=%d)", ns, err);
    return false;
  }
  ESP_LOGW(TAG, "Erased '%s' NVS namespace", ns);
  return true;
#else
  (void) ns;
  return false;
#endif
}

namespace {

class NvsSetupStore : public SetupStore {
 public:
  bool read(uint8_t &value) override {
#ifdef USE_ESP32
    nvs_handle_t handle;
    if (nvs_open(SetupStateManager::NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
      return false;  // namespace absent: a unit that was never set up
    }
    const esp_err_t err = nvs_get_u8(handle, SetupStateManager::KEY_DONE, &value);
    nvs_close(handle);
    return err == ESP_OK;
#else
    (void) value;
    return false;
#endif
  }

  bool write(uint8_t value) override {
#ifdef USE_ESP32
    nvs_handle_t handle;
    if (nvs_open(SetupStateManager::NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
      ESP_LOGE(TAG, "Failed to open NVS namespace '%s' for writing", SetupStateManager::NAMESPACE);
      return false;
    }
    esp_err_t err = nvs_set_u8(handle, SetupStateManager::KEY_DONE, value);
    if (err == ESP_OK) {
      err = nvs_commit(handle);
    }
    nvs_close(handle);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Failed to commit the setup flag to NVS (err=%d)", err);
    }
    return err == ESP_OK;
#else
    (void) value;
    return false;
#endif
  }

  bool erase() override {
#ifdef USE_ESP32
    nvs_handle_t handle;
    if (nvs_open(SetupStateManager::NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
      return false;
    }
    esp_err_t err = nvs_erase_key(handle, SetupStateManager::KEY_DONE);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
      err = ESP_OK;  // never set: already erased
    }
    if (err == ESP_OK) {
      err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err == ESP_OK;
#else
    return false;
#endif
  }
};

}  // namespace

SetupStore &SetupStateManager::nvs_store() {
  static NvsSetupStore store;
  return store;
}

void SetupStateManager::setup() {
  uint8_t value = 0;
  const bool read_ok = this->store().read(value);
  this->state_ = setup_state_from_record(read_ok, value);
  ESP_LOGI(TAG, "Setup state: %s", setup_state_name(this->state_));
}

SetupCompleteResult SetupStateManager::complete() {
  SetupCompleteResult r;
  if (this->state_ == SetupState::CONFIGURED) {
    ESP_LOGI(TAG, "Setup already complete, no write");
    r.changed = false;
    r.persisted = true;
    r.state = SetupState::CONFIGURED;
    return r;
  }
  if (!this->store().write(SETUP_DONE_MAGIC)) {
    // Fail closed: the unit stays virgin and Home Assistant may call again.
    ESP_LOGE(TAG, "Could not persist the setup flag; the unit stays virgin");
    r.changed = false;
    r.persisted = false;
    r.state = SetupState::VIRGIN;
    return r;
  }
  this->state_ = SetupState::CONFIGURED;
  ESP_LOGI(TAG, "Setup complete (flag written)");
  r.changed = true;
  r.persisted = true;
  r.state = SetupState::CONFIGURED;
  return r;
}

FactoryResetResult SetupStateManager::factory_reset(FactoryResetScope scope, ResetSink &sink) {
  FactoryResetResult r;
  r.scope = scope;
  r.state = this->state_;
  if (scope == FactoryResetScope::INVALID) {
    return r;  // the caller checks the guards; nothing is erased for an invalid scope
  }

  // 1. The flag first: a power cut in the middle leaves a unit that is already virgin but still reachable (Wi-Fi intact).
  if (!this->store().erase()) {
    ESP_LOGE(TAG, "Factory reset: could not erase the setup flag, aborting");
    return r;
  }
  this->state_ = SetupState::VIRGIN;
  r.state = SetupState::VIRGIN;
  r.flag_erased = true;

  // 2. The HVAC recipe.
  if (!sink.erase_hvac_cfg()) {
    ESP_LOGE(TAG, "Factory reset: could not erase the HVAC recipe, aborting");
    return r;
  }

  // 3. Wi-Fi last (scope FULL only): the unit goes offline until it is reconfigured through its setup AP.
  if (scope == FactoryResetScope::FULL && !sink.erase_esphome_prefs()) {
    ESP_LOGE(TAG, "Factory reset: could not erase the ESPHome preferences, aborting");
    return r;
  }

  r.ok = true;
  return r;
}

}  // namespace openhvac_core
}  // namespace esphome
