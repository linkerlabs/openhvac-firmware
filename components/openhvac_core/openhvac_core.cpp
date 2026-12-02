#include "openhvac_core.h"
#include "modules/diagnostics/fault_injector.h"
#include "openhvac_config.h"
#include "modules/telemetry/boot_banner.h"
#include "modules/telemetry/lifecycle_tokens.h"
#include "modules/hardware/provisioning_guard.h"
#include "modules/hardware/factory_calibration.h"
#include "modules/lifecycle/system_lifecycle.h"
#include "modules/lifecycle/system_evaluator.h"
#include "modules/utils/system_health.h"
#include "modules/utils/system_info.h"
#include "modules/power/power_monitor.h"
#include "modules/hvac/bus_monitor.h"
#include "modules/telemetry/diag_server.h"
#include "modules/telemetry/telemetry_streamer.h"
#include "modules/events/openhvac_events.h"
#include "modules/lifecycle/boot_qualifier.h"
#include "modules/lifecycle/ota_slot_manager.h"
#include "modules/lifecycle/system_rtc_store.h"
#include "modules/lifecycle/restart_diagnostics.h"
#include "modules/lifecycle/firmware_history.h"
#include "modules/hardware/openhvac_descriptor.h"
#include "modules/hvac/hvac_config.h"
#include "modules/utils/console_uart.h"

#include <cstdio>
#include <cstring>
#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include "esphome/components/wifi/wifi_component.h"
#ifdef USE_API_NOISE
#include <string>
#include "esphome/components/api/api_server.h"
#include "esphome/components/esphome/ota/ota_esphome.h"
#endif
#ifdef USE_ESP32
#include <esp_random.h>
#include <esp_system.h>
#endif

namespace esphome {
namespace openhvac_core {

static const char *const TAG = "openhvac.core";

// ==============================================================================
// 1. ESPHome Component Lifecycle Hooks
// ==============================================================================

void OpenHVACCore::setup() {
#ifdef USE_ESP32
  // Restart diagnostics first: snapshot how the previous boot ended (the banner and [OPENHVAC:PREV] read it) and re-arm the record.
  // The shutdown handler names an esp_restart() that nobody announced; it runs inside esp_restart() on the caller's stack.
  restart_diag::begin_boot();
  if (!restart_diag::install_shutdown_handler()) {
    ESP_LOGW(TAG, "Restart diagnostics: shutdown handler table full; unnamed esp_restart() callers will not be recorded");
  }
  restart_diag::set_stage(restart_diag::Stage::SETUP_BEGIN);
  // Locks before the OTA server listens: the API server (and with it the saved key) is set up after this component.
  this->tick_ota_lock(false);
  // Single console writer: the logger (Logger::pre_setup, called from generated main() before App.setup(), and
  // setup priority BUS+500 > HARDWARE) has already installed the UART0 driver, so stdout (banners, jig tokens)
  // can share its TX ring. Must precede the first fputs.
  if (console_uart::attach_stdout_to_driver() != console_uart::AttachResult::ATTACHED) {
    ESP_LOGW(TAG, "UART0 driver not installed; console stays in polling mode (banner/log interleave possible)");
  }
  FaultInjector::init();
  this->load_firmware_history();  // first: the lifecycle needs the verdict to dedupe a rollback
  this->bootstrap_hardware();
  this->apply_setup_ap_password();  // before Wi-Fi setup (priority WIFI), which may start the hotspot at once
  this->setup_state_.setup();  // the one read of the advisory onboarding flag (NVS ohv_setup/done), cached in RAM
  this->wire_subsystems();
  this->inspect_other_slot();  // before detect_firmware_change() (shares the read) and before the banner prints it
  restart_diag::set_stage(restart_diag::Stage::SLOTS_INSPECTED);
  this->detect_firmware_change();
  // The three sinks run inside ESPHome's OTA handler on the loop task (about 4.5 KB of stack headroom): one 224-byte token
  // buffer each, no esp_image_verify, nothing else large.
  this->ota_manager_.install_ota_guard(
      [this](const OtaRejectedEvent &evt) {
        this->event_dispatcher_.dispatch_ota_rejected(evt);
        char line[lifecycle_tokens::TOKEN_BUF_LEN];
        this->emit_token(line, lifecycle_tokens::format_ota_rejected(line, sizeof(line), evt, millis()));
      },
      // OTA_STARTED: an image still on probation is sealed VALID before the update touches flash (reason ota_started).
      [this]() {
        char line[lifecycle_tokens::TOKEN_BUF_LEN];
        this->emit_token(line, lifecycle_tokens::format_ota_started(line, sizeof(line),
                                                                     OtaSlotManager::is_running_image_on_trial(), millis()));
        this->lifecycle_.seal_trial_for_ota(millis() - this->lifecycle_.get_boot_time());
      },
      // OTA_ERROR: the transfer failed. Fire-and-forget event (the connection is usually gone) plus the console token.
      [this](const OtaFailedEvent &evt) {
        this->event_dispatcher_.dispatch_ota_failed(evt);
        char line[lifecycle_tokens::TOKEN_BUF_LEN];
        this->emit_token(line, lifecycle_tokens::format_ota_failed(line, sizeof(line), evt, millis()));
      });
  this->wifi_observer_installed_ = WifiGateObserver::install();
  this->dispatch_boot_verdicts();
  this->emit_slots_token();  // one settled line: running identity and the inspected other slot (never `pending`)
  restart_diag::set_stage(restart_diag::Stage::TOKENS_DONE);
  // Fault-injection images only (compiled out otherwise): after the boot tokens. A BOOT_PANIC image resets before Home
  // Assistant can receive its device_boot (the history stamp is written only after delivery), but the rollback is still
  // reported: the lifecycle flagged the trial in RTC (`trial_seen`), and the boot of the surviving image classifies it.
  FaultInjector::on_setup_stage();
#endif
}

// Reboot paths that go through ESPHome (restart button, API reboot, OTA, App.safe_reboot) run these hooks first.
// Both only record the cause (one RTC write, first note wins: safe_reboot runs on_safe_shutdown before on_shutdown) and flush.
void OpenHVACCore::on_safe_shutdown() {
  restart_diag::note_requested(restart_diag::Cause::SAFE_REBOOT);
  console_uart::flush(timeouts::CONSOLE_FLUSH_BEFORE_RESTART_MS);
}
void OpenHVACCore::on_shutdown() {
  restart_diag::note_requested(restart_diag::Cause::REBOOT);
  console_uart::flush(timeouts::CONSOLE_FLUSH_BEFORE_RESTART_MS);
}

void OpenHVACCore::apply_setup_ap_password() {
#if defined(USE_ESP32) && defined(USE_WIFI_AP)
  auto *wifi_component = wifi::global_wifi_component;
  if (wifi_component == nullptr || !wifi_component->has_ap()) return;
  char password[FACTORY_AP_PSK_FIELD + 1];
  const ApPasswordStatus status = FactoryData::read_ap_password(password);
  if (status != ApPasswordStatus::VALID) {
    if (status == ApPasswordStatus::INVALID) {
      ESP_LOGW(TAG, "Setup hotspot: password block in factory_data is invalid, hotspot stays open");
    } else {
      ESP_LOGI(TAG, "Setup hotspot: open (no password block in factory_data)");
    }
    return;
  }
  wifi::WiFiAP ap = wifi_component->get_ap();
  ap.set_password(password);
  wifi_component->set_ap(ap);
  ESP_LOGI(TAG, "Setup hotspot: password from factory_data");  // the password itself is never logged here
#endif
}

void OpenHVACCore::tick_ota_lock(bool fresh) {
#if defined(USE_ESP32) && defined(USE_API_NOISE)
#ifndef USE_OTA_PASSWORD
#error "API encryption needs 'password: \"\"' on 'ota: - platform: esphome', or a keyed unit accepts plain uploads"
#endif
  if (this->ota_lock_target_ == nullptr) return;
  api::APIServer *server = api::global_api_server;
  const bool key_known = server != nullptr && server->is_ready();
  const bool has_key = key_known && server->get_noise_ctx().has_psk();
  const bool was_locked = this->ota_lock_.is_locked();
  const OtaLockAction action = this->ota_lock_.update(key_known, has_key, fresh);
  if (action == OtaLockAction::NONE) return;
  if (action == OtaLockAction::OPEN) {
    this->ota_lock_target_->set_auth_password("");
    ESP_LOGI(TAG, "OTA lock: open (no API key, plain uploads accepted)");
    return;
  }
  uint8_t raw[32];
  esp_fill_random(raw, sizeof(raw));
  static const char HEX_DIGITS[] = "0123456789abcdef";
  std::string password;
  password.reserve(sizeof(raw) * 2);
  for (uint8_t b : raw) {
    password.push_back(HEX_DIGITS[b >> 4]);
    password.push_back(HEX_DIGITS[b & 0x0F]);
  }
  this->ota_lock_target_->set_auth_password(password);  // never logged, never stored
  if (!was_locked) ESP_LOGI(TAG, "OTA lock: locked (plain uploads refused)");
#endif
}

void OpenHVACCore::loop() {
#ifdef USE_ESP32
  uint32_t now = millis();
  restart_diag::tick(now);  // first_loop / stable_30s stage and the once-per-second last-uptime stamp (RTC RAM only)
  // Every tick, also in Safe Recovery. The first one replaces the password drawn in setup(), where the radio (the
  // hardware RNG's entropy source) was still off.
  this->tick_ota_lock(!this->ota_lock_password_refreshed_);
  this->ota_lock_password_refreshed_ = true;
  FaultInjector::on_loop_tick(now, this->lifecycle_.is_safe_recovery());
  if (!this->wifi_observer_installed_) {
    this->wifi_observer_installed_ = WifiGateObserver::install();  // the default event loop may not exist in setup()
  }

  // 1. Executive Hardware & Silicon Lifecycle Pacing
  this->power_monitor_.loop(now);
  bool is_safe = this->is_hardware_safe();
  bool is_wifi = this->is_wifi_connected();
  this->lifecycle_.loop(now, is_safe, is_wifi);

  // 2. Wi-Fi Association & Post-RF Rail Voltage Sampling (One-shot)
  this->handle_wifi_association(now);
  this->tick_slots_token();

  // 3. Physical HVAC Comm Bus & Diagnostic Server Poll (Bypassed in Safe Recovery)
  if (!this->lifecycle_.is_safe_recovery()) {
    this->bus_monitor_.loop(this->lifecycle_.get_boot_time());
    this->diag_server_.loop();
  }

  // 4. Observability & Periodic Health Telemetry
  this->telemetry_.loop();
  this->health_.loop(now);
  this->tick_health_telemetry(now);

  // 5. Asynchronous Event Dispatcher
  this->event_dispatcher_.dispatch_power_fault(this->power_monitor_.as_event(), now);
  this->event_dispatcher_.loop(now);

  // 6. Physical Status LED Priority Tick
  this->update_status_led(now, is_wifi, is_safe);
#endif
}

// ==============================================================================
// 2. Setup Phase Orchestrators
// ==============================================================================

void OpenHVACCore::bootstrap_hardware() {
#ifdef USE_ESP32
  // 1. Anchor immutable binary inventory descriptor in .rodata
  anchor_openhvac_descriptor();

  // 2. Silicon Lifecycle (RTC reset reason, reboot counters) then Failsafe Boot Window (BOOT-pin hold)
  this->lifecycle_.setup(this->image_is_new_);
  restart_diag::set_stage(restart_diag::Stage::RTC_READY);
  this->lifecycle_.set_radio_mode(
      ProvisioningGuard::evaluate_boot_window(OPENHVAC_PIN_STATUS_LED, RadioMode::NORMAL_WIFI));

  // 3. Hardware Identity: eFuse / factory_data resolved once into a single board descriptor
  this->identity_.resolve();
  const BoardProfile *hw = this->identity_.get_profile();

  // 4. Stall gate for unprovisioned silicon (halts immediately to protect physical hardware)
  ProvisioningGuard::halt_if_unprovisioned(this->identity_.is_provisioned(), OPENHVAC_PIN_STATUS_LED);

  // 5. Execute autonomous self-calibration if triggered
  if (this->lifecycle_.is_no_radio_mode()) {
    FactoryCalibration::execute_self_calibration(hw, OPENHVAC_PIN_STATUS_LED);
  }

  // 6. Power Rail Monitor & Level-Shifter Hardware
  this->power_monitor_.setup(hw);

  // 7. Status LED Physical Indicator Initializer
  this->status_led_.setup(OPENHVAC_PIN_STATUS_LED);
  this->status_led_.set_ota_trial(this->lifecycle_.is_ota_trial());
  this->status_led_.set_hardware_fault(!this->is_hardware_safe());
#endif
}

void OpenHVACCore::wire_subsystems() {
#ifdef USE_ESP32
  // 1. Bus Frame Snoop Callback: activity wink, flight log, & live telemetry
  this->bus_monitor_.set_frame_callback([this](const BusFrameEvent &e) {
    if (e.dir == BusDirection::RX) {
      this->status_led_.trigger_activity_wink(e.timestamp_ms);
    }
    this->telemetry_.on_bus_frame(e.timestamp_ms, bus_direction_str(e.dir), e.data, e.len);
    if (this->telemetry_.is_verbose_debug()) {
      this->telemetry_.log_uart_frame(bus_direction_str(e.dir), e.data, e.len);
    }
  });

  // 2. HVAC Online Latched Confirmation: banner
  this->bus_monitor_.set_hvac_online_callback([this](const HvacOnlineEvent &) {
    // Banner only. `bus_status_changed` comes from the bus state machine (set_status_callback below), the single
    // source of bus transitions: feeding the debouncer from here too sent two events per boot.
    BootBanner::dump_hvac_connected(this->snapshot(), this->telemetry_.live_diag());
  });

  this->bus_monitor_.setup();

  // 3. Out-of-band Diagnostic Server on-connect snapshot
  this->diag_server_.set_on_connect([this](DiagServer &stream) {
    this->telemetry_.on_diag_connect(this->snapshot());
  });

  // 4. Observability: Climate State & Driver Logger Interceptors
  this->telemetry_.setup(&this->diag_server_);

  // 5. Wire Lifecycle & Bus Callbacks to Event Dispatcher
  this->lifecycle_.set_stability_callback([this](const StabilityQualifiedEvent &e) {
    this->status_led_.set_ota_trial(false);
    this->event_dispatcher_.dispatch_stability_sealed(e);
    // Also runs inside the OTA handler when an update seals a trial image: one token buffer, nothing large.
    char line[lifecycle_tokens::TOKEN_BUF_LEN];
    this->emit_token(line, lifecycle_tokens::format_commit(line, sizeof(line), e, millis()));
    this->on_image_committed();
  });

  // Stack: runs from SystemLifecycle::loop on the loop task; the dispatch may flush every pending latch (the payload is the
  // dispatcher's member), then one 224-byte token buffer.
  this->lifecycle_.set_recovery_cleared_callback([this](const char *slot, uint32_t uptime_s) {
    const SafeRecoveryClearedEvent cleared{slot, uptime_s};
    this->event_dispatcher_.dispatch_safe_recovery_cleared(cleared);
    char line[lifecycle_tokens::TOKEN_BUF_LEN];
    this->emit_token(line, lifecycle_tokens::format_recovery_cleared(line, sizeof(line), cleared, millis()));
  });

  // The bus state machine is the single source of `bus_status_changed` (one event per verdict / AC link change).
  this->bus_monitor_.set_status_callback([this](const BusStatusEvent &e) {
    this->event_dispatcher_.dispatch_bus_status(e);
  });

  // `recipe_changed` (service / reset): the effective state AFTER the change, read from the bus snapshot.
  this->bus_monitor_.set_recipe_changed_callback([this](RecipeChangeSource source, bool persisted) {
    const BusSnapshot bus = this->bus_monitor_.snapshot();
    RecipeChangedEvent evt;
    evt.source = (source == RecipeChangeSource::SERVICE) ? "service" : "reset";
    evt.brand = system_info::get_brand();
    evt.recipe = bus.recipe_id;
    evt.recipe_src = bus.recipe_src;
    evt.recipe_ovr = bus.recipe_ovr;
    evt.uart_cfg = bus.uart_cfg;
    evt.baud = bus.baud;
    evt.persisted = persisted;
    this->event_dispatcher_.dispatch_recipe_changed(evt);
  });

  this->telemetry_.set_verbose_changed_callback([this](bool enabled) {
    this->event_dispatcher_.dispatch_verbose_debug_changed({enabled});
  });

  this->lifecycle_.set_trial_extended_callback([this](const TrialExtendedEvent &e) {
    this->event_dispatcher_.dispatch_trial_extended(e);
  });

  // device_boot: re-armed on every API connect, flushed first (checked delivery). The history stamp follows its delivery.
  this->event_dispatcher_.set_device_boot_provider([this](EventPayload &payload) { this->fill_device_boot(payload); });
  this->event_dispatcher_.set_device_boot_delivered_callback([this]() { this->on_device_boot_delivered(); });

  // 6. Persistent rollback alert is cleared once the event has reached Home Assistant
  this->event_dispatcher_.set_rollback_ack_callback([]() {
    RtcStateStore::acknowledge_alert();
  });

  // 7. Service handlers (slot swap, complete_setup, factory_reset): everything they touch goes through these ports.
  CoreCommands::Ports ports;
  ports.setup = &this->setup_state_;
  ports.events = &this->event_dispatcher_;
  ports.ota = &this->ota_manager_;
  ports.reset_recipe = [this]() { return this->bus_monitor_.reset_config(); };
  ports.erase_wifi_prefs = []() { return nvs_erase_namespace(ESPHOME_PREFS_NAMESPACE); };
  ports.ota_trial_active = [this]() {
    const LifecycleSnapshot lc = this->lifecycle_.snapshot();
    return lc.ota_trial && !lc.boot_stable;  // the same expression as device_boot.trial_active
  };
  // esp_restart after a console flush (the path the slot swap uses; ESP_RST_SW is not an unstable boot). Not App.safe_reboot():
  // its preference sync would write pending ESPHome preferences back into the namespace just erased.
  ports.schedule_restart = [this]() {
    this->set_timeout("ohv_factory_reset", 1000, []() {
      restart_diag::note_requested(restart_diag::Cause::FACTORY_RESET);
      console_uart::flush(timeouts::CONSOLE_FLUSH_BEFORE_RESTART_MS);
      esp_restart();
    });
  };
  ports.emit_token = [this](const char *line, size_t len) { this->emit_token(line, len); };
  this->commands_.bind(std::move(ports));
#endif
}

// The service handlers live in CoreCommands (modules/commands/core_commands.h); the core only forwards. The ports are bound once in
// wire_subsystems().
bool OpenHVACCore::request_slot_swap() { return this->commands_.request_slot_swap(); }

void OpenHVACCore::complete_setup() { this->commands_.complete_setup(); }

void OpenHVACCore::request_factory_reset(const std::string &confirm, const std::string &scope_text) {
  this->commands_.request_factory_reset(confirm, scope_text);
}

// Headers-only inspection of the other OTA slot (otadata state, app descriptor, 80-byte OpenHVAC descriptor; never hashed),
// once per boot, in setup() before the banner. A handful of flash reads: the same reads detect_firmware_change() always
// did for a new image, now shared through the kept result (OtaSlotManager::inspect_inactive_slot() caches). Because it
// runs here, the banner prints the real `Other Slot` line, `[OPENHVAC:SLOTS]` is settled at its first line, and
// `prev_status` / the `history` slice never read `pending` after setup.
// Stack: one SlotInspectionResult (about 400 B of std::string members) plus the inspector's frame (256-byte app
// descriptor, 80-byte OpenHVAC descriptor) on the 8 KB loop task, the same budget as read_other_slot_identity() had.
// The elapsed time is logged so the boot cost is measured on every boot, not guessed.
void OpenHVACCore::inspect_other_slot() {
#ifdef USE_ESP32
  const uint32_t t0 = micros();
  this->ota_manager_.inspect_inactive_slot();
  ESP_LOGI(TAG, "Other OTA slot inspected (headers only) in %u us", (unsigned int) (micros() - t0));
#endif
}

// Reads the one NVS value ("which image did I already handle?") and decides, before anything else runs, whether the
// running image is new. The lifecycle needs that verdict during its own setup to dedupe a persistent rollback state.
void OpenHVACCore::load_firmware_history() {
  this->running_image_ = running_firmware_identity();
  this->has_stored_stamp_ = this->firmware_history_.load_last_stamp(this->stored_stamp_);
  this->image_is_new_ =
      is_new_image_since_last_boot(this->has_stored_stamp_ ? &this->stored_stamp_ : nullptr, this->running_image_);
}

// Classifies how the running firmware differs from the one that ran before it, then remembers the running image.
// All "from" details come from the other OTA slot, which always holds the previous firmware. The result is announced
// later, in dispatch_boot_verdicts(). The saved recipe is NOT touched here: see on_image_committed().
void OpenHVACCore::detect_firmware_change() {
  const uint64_t *stored = this->has_stored_stamp_ ? &this->stored_stamp_ : nullptr;

  // Why: a user-requested slot swap leaves a note in RTC RAM; the boot that applies it reports "revert", and so does
  // every later boot until device_boot is delivered (the note is cleared there, see on_device_boot_delivered).
  const bool manual_revert = RtcStateStore::manual_revert_pending();

  // The other slot always holds the previous image; it is the boot's kept inspection (made in setup(), no flash read here).
  FirmwareIdentity other_slot_image;
  const bool has_other_slot_image = this->ota_manager_.read_other_slot_identity(other_slot_image);

  this->boot_change_ = classify_firmware_change(stored, this->running_image_,
                                                has_other_slot_image ? &other_slot_image : nullptr,
                                                this->lifecycle_.is_rollback_unreported(), manual_revert);
  // The stamp is NOT written here any more. It is written when Home Assistant has received the change (device_boot
  // delivered), so a reset before HA subscribes reports the same change again on the next boot.
}

// Home Assistant received device_boot (once per API connect). The first delivery of a boot stamps the firmware history
// (one NVS write per delivered change, never per connect: later deliveries find the stamp current) and clears the
// hand-over notes that were kept until delivery (manual revert, rollback counted).
// Stack: one 224-byte token buffer on the loop task (delivery runs from EventDispatcher::loop / dispatch_*).
void OpenHVACCore::on_device_boot_delivered() {
#ifdef USE_ESP32
  bool stamped = false;
  if (!this->change_acknowledged_) {
    this->change_acknowledged_ = true;
    const uint64_t *stored = this->has_stored_stamp_ ? &this->stored_stamp_ : nullptr;
    stamped = this->firmware_history_.remember_running(this->running_image_, stored);
    if (stamped && sha_hex_to_stamp(this->running_image_.sha, this->stored_stamp_)) {
      this->has_stored_stamp_ = true;
    }
    RtcStateStore::clear_manual_revert();
    RtcStateStore::acknowledge_report();
  }
  char line[lifecycle_tokens::TOKEN_BUF_LEN];
  this->emit_token(line, lifecycle_tokens::format_device_boot(line, sizeof(line), this->boot_id_.c_str(),
                                                              firmware_change_kind_str(this->boot_change_.kind), stamped,
                                                              millis()));
#endif
}

// 64 random bits, once per boot, lazily at the first connect (Wi-Fi is up by then, so esp_random() is hardware random).
// RAM only: a reset, panic or OTA reboot always produces a new id, which is what Home Assistant dedupes on.
void OpenHVACCore::ensure_boot_id() {
#ifdef USE_ESP32
  if (!this->boot_id_.valid()) {
    this->boot_id_.ensure(esp_random(), esp_random());
  }
#endif
}

// Everything Home Assistant used to poll after a connect, built from live state on every connect. The payload is the
// dispatcher's member (nothing large on the stack): PlatformSnapshot (asserted < 512 B) + SystemVerdict (~60 B) here.
// Heap: none in this function; the request vector inside EventDispatcher::emit_event is the only transient allocation.
void OpenHVACCore::fill_device_boot(EventPayload &payload) {
#ifdef USE_ESP32
  this->ensure_boot_id();
  const PlatformSnapshot snap = this->snapshot();
  const SystemVerdict verdict = SystemVerdict::evaluate(snap);
  restart_diag::set_stage(restart_diag::Stage::API_CONNECTED);  // one RTC byte write at most (stage only advances)
  write_device_boot(snap, verdict, this->boot_id_.c_str(), payload);
#else
  (void) payload;
#endif
}

// The image passed its probation and is sealed valid. The one place a saved recipe of another brand is erased: after a
// brand switch the new brand ran its trial on the compiled base (a recipe of the old brand is never applied), and a
// recipe applied from Home Assistant during the trial carries the new brand tag and survives.
void OpenHVACCore::on_image_committed() {
  if (!this->bus_monitor_.erase_recipe_of_other_brand()) {
    return;
  }
  this->recipe_cleared_ = true;
  // The erased record was never applied (brand tag mismatch), so the effective recipe did not change: report the
  // current (compiled) state. Informational, latched until Home Assistant connects.
  const BusSnapshot bus = this->bus_monitor_.snapshot();
  RecipeChangedEvent evt;
  evt.source = "brand_switch";
  evt.brand = system_info::get_brand();
  evt.recipe = bus.recipe_id;
  evt.recipe_src = bus.recipe_src;
  evt.recipe_ovr = bus.recipe_ovr;
  evt.uart_cfg = bus.uart_cfg;
  evt.baud = bus.baud;
  evt.persisted = true;  // the erase of the foreign record succeeded (erase_recipe_of_other_brand returned true)
  this->event_dispatcher_.dispatch_recipe_changed(evt);
}

// Re-emits [OPENHVAC:SLOTS] whenever the kept inspection is overwritten (a failed swap verify marks the other slot
// invalid); the first, settled line is written at the end of setup(). A bench reads this instead of the banner's
// "Other Slot" line. Cost per loop: one integer compare.
void OpenHVACCore::tick_slots_token() {
#ifdef USE_ESP32
  if (this->ota_manager_.other_slot_generation() == this->slots_token_gen_) {
    return;
  }
  this->emit_slots_token();
#endif
}

// First call is from setup() (the other slot is already inspected, so the line is settled and a bench knows the running
// brand before the probation gates run); later calls follow each overwrite. ~100 B OtherSlotInfo + 320 B line buffer on
// the 8 KB loop task.
void OpenHVACCore::emit_slots_token() {
#ifdef USE_ESP32
  this->slots_token_gen_ = this->ota_manager_.other_slot_generation();
  const OtherSlotInfo info = this->ota_manager_.get_other_slot_info();
  char line[lifecycle_tokens::SLOTS_BUF_LEN];
  const char *sha = (info.has_image && info.image.has_sha()) ? info.image.sha : nullptr;
  const char *running_sha = this->running_image_.has_sha() ? this->running_image_.sha : nullptr;
  this->emit_token(line, lifecycle_tokens::format_slots(
                             line, sizeof(line), this->ota_manager_.get_running_partition_name(),
                             this->running_image_.brand, this->running_image_.version, running_sha, info.slot,
                             other_slot_status_str(info.status), info.has_image ? info.image.brand : nullptr,
                             info.has_image ? info.image.version : nullptr, info.has_image ? info.image.commit : nullptr,
                             sha, millis()));
#endif
}

void OpenHVACCore::dispatch_boot_verdicts() {
  // The events go to Home Assistant (latched until it subscribes); the same facts are also written as one-line
  // [OPENHVAC:*] tokens after the banner (see lifecycle_tokens.h), so a console or TCP reader needs no prose parsing.
  const char *slot = this->ota_manager_.get_running_partition_name();
  const bool on_trial = this->lifecycle_.is_ota_trial();
  const bool in_recovery = this->lifecycle_.is_safe_recovery();
  const bool rolled_back = this->lifecycle_.is_ota_rolled_back();

  OtaTrialStartedEvent trial;
  if (on_trial) {
    std::string ver = system_info::get_firmware_version();
    trial = OtaTrialStartedEvent{slot, ver.c_str(), ota_constants::PROBATION_S, SystemLifecycle::get_boot_count()};
    this->event_dispatcher_.dispatch_trial_started(trial);
  }

  SafeRecoveryEnteredEvent recovery;
  if (in_recovery) {
    recovery = SafeRecoveryEnteredEvent{slot, SystemLifecycle::get_unstable_reboot_count(),
                                        this->lifecycle_.get_reset_reason(), true};
    this->event_dispatcher_.dispatch_safe_recovery_entered(recovery);
  }

  OtaRollbackEvent rollback;
  if (rolled_back) {
    rollback = this->lifecycle_.get_rollback_event(slot);
    this->event_dispatcher_.dispatch_rollback(rollback);
  }

  // What this boot changed (kind, from_*) reaches Home Assistant in device_boot, built at every connect from boot_change_.

  // An OTA was rejected just before this reboot: the live event is usually lost, so send it again (after_reboot).
  char rejected_reason[16];
  char rejected_brand[16];
  OtaRejectedEvent rejection;
  bool was_rejected = false;
  if (RtcStateStore::consume_rejection(rejected_reason, sizeof(rejected_reason), rejected_brand,
                                            sizeof(rejected_brand))) {
    rejection.reason = rejected_reason;
    rejection.found_brand = rejected_brand;
    rejection.running_brand = system_info::get_brand();
    this->event_dispatcher_.dispatch_ota_rejected_after_reboot(rejection);
    rejection.after_reboot = true;
    was_rejected = true;
  }

  // Unknown (future) revision: informational event only; the board runs on the newest known profile.
  if (this->identity_.is_unknown_revision()) {
    this->event_dispatcher_.dispatch_profile_mismatch(
        {this->identity_.get_newest_known_rev(), this->identity_.get_board_rev()});
  }

  // Announce Unified Diagnostic & Identity Banner
  restart_diag::set_stage(restart_diag::Stage::BANNER_STARTED);
  BootBanner::dump(this->snapshot(), nullptr);
  restart_diag::set_stage(restart_diag::Stage::BANNER_DONE);

  // Lifecycle tokens, after [OPENHVAC:BOOT]. CHANGE is written on every boot (kind=none included) so a reader can
  // count boots by it; PREV (how the previous boot ended) follows it. Stack: one 224-byte buffer, setup() runs on the 8 KB loop task.
  char line[lifecycle_tokens::TOKEN_BUF_LEN];
  const uint32_t up_ms = millis();
  this->emit_token(line, lifecycle_tokens::format_change(line, sizeof(line), this->boot_change_, slot, up_ms));
  this->emit_token(line, lifecycle_tokens::format_prev(line, sizeof(line), restart_diag::previous(), up_ms));
  if (on_trial) {
    this->emit_token(line, lifecycle_tokens::format_trial(line, sizeof(line), trial, up_ms));
  }
  if (in_recovery) {
    this->emit_token(line, lifecycle_tokens::format_recovery_entered(line, sizeof(line), recovery, up_ms));
  }
  if (rolled_back) {
    this->emit_token(line, lifecycle_tokens::format_rollback(line, sizeof(line), rollback, up_ms));
  }
  if (was_rejected) {
    this->emit_token(line, lifecycle_tokens::format_ota_rejected(line, sizeof(line), rejection, up_ms));
  }
}

void OpenHVACCore::emit_token(const char *line, size_t len) {
#ifdef USE_ESP32
  if (len == 0) {
    return;
  }
  console_uart::write(line, len);
  // Live TCP diagnostic client: the boot capture seals at about 8 KB (before the 30 s commit), so lifecycle lines are
  // also sent here directly; no client means no cost.
  if (this->diag_server_.is_client_connected()) {
    this->diag_server_.send(reinterpret_cast<const uint8_t *>(line), len);
  }
#else
  (void) line;
  (void) len;
#endif
}

// Every timeouts::PERIODIC_HEALTH_DUMP_MS: commit the sampler / loop / rail windows and hand the
// result to the streamer. The streamer never reaches into the modules itself.
void OpenHVACCore::tick_health_telemetry(uint32_t now) {
#ifdef USE_ESP32
  // F-30: when a probation scorecard (~0.9 KB) was just printed, this box (~1.4 KB) waits one second for the console to
  // drain. This covers scorecard-first only; the 4 KB TX ring holds both in either order. The box itself is not shrunk.
  if (BootQualifier::consume_scorecard_printed()) {
    this->health_pacer_.note_console_burst(now);
  }
  if (!this->health_pacer_.due(now)) {
    return;
  }
  this->health_pacer_.fired(now);

  const PlatformSnapshot snap = this->snapshot();
  SystemHealthTelemetry health{};
  this->health_.commit_windows(health);
  health.loop = this->lifecycle_.commit_loop_window();
  health.rail = this->power_monitor_.commit_voltage_window();
  health.lifetime_min_heap = snap.health.min_free_heap;
  health.task_stack_free = snap.health.task_stack_free;
  health.lifetime_max_loop = snap.lifecycle.max_loop_ms;
  health.voltage_dip_mv = snap.power.max_dip_mv;
  health.core_temp_c = snap.health.core_temp_c;
  health.uptime_sec = now / 1000;
  health.framing_errors = snap.bus.framing_errors;
  health.parity_errors = snap.bus.parity_errors;
  health.fifo_overflows = snap.bus.fifo_overflows;
  health.break_detects = snap.bus.break_detects;
  health.nvs = read_nvs_stats();  // page counters from RAM, once per health window (not per loop tick)

  this->telemetry_.on_health(now, health);
#else
  (void) now;
#endif
}

PlatformSnapshot OpenHVACCore::snapshot() const {
  PlatformSnapshot s;
  s.power = this->power_monitor_.snapshot();
  s.bus = this->bus_monitor_.snapshot();
  s.lifecycle = this->lifecycle_.snapshot();
  s.identity = this->identity_.snapshot();
  s.health = this->health_.snapshot();
  s.history.other_slot = this->ota_manager_.get_other_slot_info();
  s.history.last_change = this->boot_change_;
  s.history.recipe_cleared = this->recipe_cleared_;
  s.verbose_debug = this->telemetry_.is_verbose_debug();
  s.setup_state = this->setup_state_.get_state();
  return s;
}

// ==============================================================================
// 3. Loop Task Handlers & State Predicates
// ==============================================================================

void OpenHVACCore::handle_wifi_association(uint32_t now) {
#ifdef USE_ESP32
  if (this->wifi_rf_sampled_ || !this->is_wifi_connected()) {
    return;
  }

  this->wifi_rf_sampled_ = true;
  uint16_t assoc_ms = static_cast<uint16_t>(now - this->lifecycle_.get_boot_time());
  int8_t rssi = static_cast<int8_t>(wifi::global_wifi_component->wifi_rssi());
  this->lifecycle_.record_wifi_connected(assoc_ms, rssi);

  this->power_monitor_.sample_post_rf();
  this->diag_server_.init(ports::DIAG_SERVER);

  // Announce Wi-Fi connection marker on UART0 console
  BootBanner::dump_wifi_connected(this->snapshot(), nullptr);
  restart_diag::set_stage(restart_diag::Stage::WIFI_ONLINE);
#endif
}

void OpenHVACCore::update_status_led(uint32_t now, bool is_wifi_connected, bool is_hardware_safe) {
#ifdef USE_ESP32
  this->status_led_.set_wifi_connected(is_wifi_connected);
  this->status_led_.set_hardware_fault(!is_hardware_safe);
  this->status_led_.set_bus_fault(this->bus_monitor_.is_bus_fault());
  this->status_led_.tick(now);
#endif
}

bool OpenHVACCore::is_hardware_safe() const {
  return evaluate_hardware_safe(this->power_monitor_.is_fault());
}

bool OpenHVACCore::is_wifi_connected() const {
#ifdef USE_ESP32
  return wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected();
#else
  return false;
#endif
}

}  // namespace openhvac_core
}  // namespace esphome
