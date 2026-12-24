#include "esphome/core/defines.h"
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
#include "modules/utils/timer_math.h"
#include "modules/utils/uptime.h"

#include <cstdio>
#include <cstring>
#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include "esphome/core/application.h"
#include "esphome/components/wifi/wifi_component.h"
#ifdef USE_CAPTIVE_PORTAL
#include "esphome/components/captive_portal/captive_portal.h"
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
  this->ota_lock_.setup();
  // Single console writer: the logger (Logger::pre_setup, called from generated main() before App.setup(), and
  // setup priority BUS+500 > HARDWARE) has already installed the UART0 driver, so stdout (banners, jig tokens)
  // can share its TX ring. Must precede the first fputs.
  if (console_uart::attach_stdout_to_driver() != console_uart::AttachResult::ATTACHED) {
    ESP_LOGW(TAG, "UART0 driver not installed; console stays in polling mode (banner/log interleave possible)");
  }
  FaultInjector::init();
  this->bind_boot_reporter();
  this->reporter_.load_firmware_history();  // first: the lifecycle needs the verdict to dedupe a rollback
  this->bootstrap_hardware();
  // Safe Recovery: the HVAC library is the suspect, so it does not run. On a board that may not use the bus it has no
  // pins, so it does not run either. Neither changes the lifecycle state: the unit stays online and can be updated.
  const BusVerdict bus_verdict = this->identity_.get_bus_verdict();
  this->hvac_bus_allowed_ = bus_verdict == BusVerdict::ALLOWED;
  if (this->lifecycle_.is_safe_recovery() || !this->hvac_bus_allowed_) {
    this->disable_hvac_library();
  }
  if (this->lifecycle_.is_safe_recovery()) {
    ESP_LOGW(TAG, "Safe Recovery: the HVAC library is disabled (marked failed); restart, power cycle or a new image re-arms it");
  }
  if (!this->hvac_bus_allowed_) {
    ESP_LOGE(TAG, "HVAC bus off: %s. The HVAC library is disabled; Wi-Fi and updates stay on", bus_verdict_text(bus_verdict));
  }
  apply_setup_ap_name();  // before Wi-Fi setup too: the hotspot name gets the board's MAC suffix
  apply_setup_ap_password();  // before Wi-Fi setup (priority WIFI), which may start the hotspot at once
  this->setup_state_.setup();  // the one read of the advisory onboarding flag (NVS ohv_setup/done), cached in RAM
  this->wire_subsystems();
  this->inspect_other_slot();  // before detect_firmware_change() (shares the read) and before the banner prints it
  restart_diag::set_stage(restart_diag::Stage::SLOTS_INSPECTED);
  this->reporter_.detect_firmware_change();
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
        this->lifecycle_.seal_trial_for_ota(elapsed_ms(millis(), this->lifecycle_.get_boot_time()));
      },
      // OTA_ERROR: the transfer failed. Fire-and-forget event (the connection is usually gone) plus the console token.
      [this](const OtaFailedEvent &evt) {
        this->event_dispatcher_.dispatch_ota_failed(evt);
        char line[lifecycle_tokens::TOKEN_BUF_LEN];
        this->emit_token(line, lifecycle_tokens::format_ota_failed(line, sizeof(line), evt, millis()));
      });
  this->wifi_observer_installed_ = WifiGateObserver::install();
  this->reporter_.dispatch_boot_verdicts();
  this->reporter_.emit_slots_token();  // one settled line: running identity and the inspected other slot (never `pending`)
  restart_diag::set_stage(restart_diag::Stage::TOKENS_DONE);
  // Fault-injection images only (compiled out otherwise): after the boot tokens. A BOOT_PANIC image resets before Home
  // Assistant can receive its device_boot (the history stamp is written only after delivery), but the rollback is still
  // reported: the lifecycle flagged the trial in RTC (`trial_seen`), and the boot of the surviving image classifies it.
  FaultInjector::on_setup_stage();
#endif
}

// Our setup priority (HARDWARE) is above every library's, so ESPHome has not set the library up yet and, from now on, skips
// its setup, loop, poller and timers. Home Assistant commands can still reach its control(); the fault tests check that
// this is harmless (and on a refused board its UART has no pins).
void OpenHVACCore::disable_hvac_library() {
#ifdef USE_ESP32
  if (this->hvac_component_ == nullptr) {
    return;
  }
  this->hvac_component_->mark_failed();
#ifdef USE_CLIMATE
  // Home Assistant must show "unknown", not a temperature nobody is applying. A command still reaches control(), and the
  // library publishes what was asked; state callbacks run before the API reads the entity, so clearing the flag there
  // keeps the card empty. Gone at the next boot that runs the library.
  if (this->hvac_climate_ != nullptr) {
    this->hvac_climate_->add_on_state_callback([](climate::Climate &climate) { climate.set_has_state(false); });
  }
#endif
#endif
}

// Reboot paths that go through ESPHome (restart button, API reboot, OTA, App.safe_reboot) run these hooks first.
// Both only record the cause (one RTC write, first note wins: safe_reboot runs on_safe_shutdown before on_shutdown) and flush.
void OpenHVACCore::on_safe_shutdown() {
  restart_diag::note_requested(restart_diag::Cause::SAFE_REBOOT);
  SystemLifecycle::rearm_hvac_library();
  console_uart::flush(timeouts::CONSOLE_FLUSH_BEFORE_RESTART_MS);
}
void OpenHVACCore::on_shutdown() {
  restart_diag::note_requested(restart_diag::Cause::REBOOT);
  SystemLifecycle::rearm_hvac_library();
  console_uart::flush(timeouts::CONSOLE_FLUSH_BEFORE_RESTART_MS);
}

void OpenHVACCore::loop() {
#ifdef USE_ESP32
  uint32_t now = millis();
  restart_diag::tick(now);  // first_loop / stable_30s stage and the once-per-second last-uptime stamp (RTC RAM only)
  this->ota_lock_.loop();  // every tick, also in Safe Recovery
  FaultInjector::on_loop_tick(now, this->lifecycle_.is_safe_recovery());
  if (!this->wifi_observer_installed_) {
    this->wifi_observer_installed_ = WifiGateObserver::install();  // the default event loop may not exist in setup()
  }

  // 1. Executive Hardware & Silicon Lifecycle Pacing
  this->power_monitor_.loop(now);
  bool is_safe = this->is_hardware_safe();
  bool is_wifi = this->is_wifi_connected();
  this->loop_profile_.tick(now, elapsed_ms(now, this->lifecycle_.get_boot_time()));
  this->lifecycle_.loop(now, is_safe, is_wifi, this->loop_profile_.max_duration_ms);

  // 2. Wi-Fi Association & Post-RF Rail Voltage Sampling (One-shot)
  this->handle_wifi_association(now);
  this->reporter_.tick_slots_token();

  // 3. Physical HVAC Comm Bus & Diagnostic Server Poll (Bypassed in Safe Recovery; the bus also on a refused board,
  // where a silent bus would read as a disconnected cable)
  if (!this->lifecycle_.is_safe_recovery()) {
    if (this->hvac_bus_allowed_) {
      this->bus_monitor_.loop(this->lifecycle_.get_boot_time());
    }
    this->open_diag_server();  // also after a recovery that cleared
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

void OpenHVACCore::bind_boot_reporter() {
#ifdef USE_ESP32
  BootReporter::Ports ports;
  ports.events = &this->event_dispatcher_;
  ports.lifecycle = &this->lifecycle_;
  ports.ota = &this->ota_manager_;
  ports.bus = &this->bus_monitor_;
  ports.identity = &this->identity_;
  ports.snapshot = [this]() { return this->snapshot(); };
  ports.emit_token = [this](const char *line, size_t len) { this->emit_token(line, len); };
  ports.running_image = []() { return running_firmware_identity(); };
  ports.random32 = []() { return static_cast<uint32_t>(esp_random()); };
  this->reporter_.bind(std::move(ports));
#endif
}

void OpenHVACCore::bootstrap_hardware() {
#ifdef USE_ESP32
  // 1. Anchor immutable binary inventory descriptor in .rodata
  anchor_openhvac_descriptor();

  // 2. Silicon Lifecycle (RTC reset reason, reboot counters) then Failsafe Boot Window (BOOT-pin hold)
  this->lifecycle_.setup(this->reporter_.image_is_new());
  restart_diag::set_stage(restart_diag::Stage::RTC_READY);
  // 3. Hardware Identity: eFuse / factory_data resolved once into a single board descriptor. The status LED pin and the
  // UART pin gate have usually done it already. It comes before the BOOT window, which needs the board's LED pin.
  this->identity_.ensure_resolved();
  const int led_pin = this->identity_.get_led_pin();  // NO_PIN for a board that is not listed: nothing is driven
  this->lifecycle_.set_radio_mode(ProvisioningGuard::evaluate_boot_window(led_pin, RadioMode::NORMAL_WIFI));
  this->ota_manager_.set_board_model(this->identity_.descriptor().model);  // before the first slot inspection
#ifdef USE_CAPTIVE_PORTAL
  if (captive_portal::global_captive_portal != nullptr) {
    captive_portal::global_captive_portal->set_hardware_revision(this->identity_.get_board_rev());
  }
#endif
  // Bus and sense pins only for a board that may use the bus: no borrowed pin map, so no voltage measurement either.
  const BoardProfile *hw = this->identity_.get_pin_profile();

  // 4. Stall gate for unprovisioned silicon (halts immediately to protect physical hardware)
  ProvisioningGuard::halt_if_unprovisioned(this->identity_.is_provisioned());

  // 5. Execute autonomous self-calibration if triggered
  if (this->lifecycle_.is_no_radio_mode()) {
    FactoryCalibration::execute_self_calibration(hw, led_pin);
  }

  // 6. Power Rail Monitor & Level-Shifter Hardware
  this->power_monitor_.setup(hw);

  // 7. Status LED Physical Indicator Initializer
  this->status_led_.setup(led_pin);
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

  // 3. Out-of-band Diagnostic Server: security rule and on-connect snapshot
  this->diag_server_.set_security(&this->diag_security_);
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
    this->reporter_.on_image_committed();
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
  this->event_dispatcher_.set_device_boot_provider(
      [this](EventPayload &payload) { this->reporter_.fill_device_boot(payload); });
  this->event_dispatcher_.set_device_boot_delivered_callback([this]() { this->reporter_.on_device_boot_delivered(); });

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
      SystemLifecycle::rearm_hvac_library();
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
  health.loop = this->loop_profile_.windowed.commit_window();
  health.rail = this->power_monitor_.commit_voltage_window();
  health.lifetime_min_heap = snap.health.min_free_heap;
  health.task_stack_free = snap.health.task_stack_free;
  health.lifetime_max_loop = this->loop_profile_.max_duration_ms;
  health.voltage_dip_mv = snap.power.max_dip_mv;
  health.core_temp_c = snap.health.core_temp_c;
  health.uptime_sec = uptime_seconds();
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
  s.history.last_change = this->reporter_.boot_change();
  s.history.recipe_cleared = this->reporter_.recipe_cleared();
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
  uint16_t assoc_ms = static_cast<uint16_t>(elapsed_ms(now, this->lifecycle_.get_boot_time()));
  int8_t rssi = static_cast<int8_t>(wifi::global_wifi_component->wifi_rssi());
  this->lifecycle_.record_wifi_connected(assoc_ms, rssi);

  this->power_monitor_.sample_post_rf();
  this->open_diag_server();

  // Announce Wi-Fi connection marker on UART0 console
  BootBanner::dump_wifi_connected(this->snapshot(), nullptr);
  restart_diag::set_stage(restart_diag::Stage::WIFI_ONLINE);
#endif
}

void OpenHVACCore::open_diag_server() {
#ifdef USE_ESP32
  if (this->diag_opened_ || !this->wifi_rf_sampled_ || this->lifecycle_.is_safe_recovery()) {
    return;
  }
  this->diag_opened_ = true;
  this->diag_server_.init(ports::DIAG_SERVER);
#endif
}

void OpenHVACCore::update_status_led(uint32_t now, bool is_wifi_connected, bool is_hardware_safe) {
#ifdef USE_ESP32
  this->status_led_.set_wifi_connected(is_wifi_connected);
  this->status_led_.set_no_radio(this->lifecycle_.is_no_radio_mode());
  this->status_led_.set_esphome_error((App.get_app_state() & STATUS_LED_ERROR) != 0);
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
