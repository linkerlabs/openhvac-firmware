#include "openhvac_core.h"
#include "openhvac_config.h"
#include <cstdio>
#include <array>
#include <cmath>
#include "esphome/core/log.h"
#include "esphome/components/wifi/wifi_component.h"
#include "esphome/components/network/util.h"
#include "esphome/components/climate/climate_mode.h"
#include "esphome/components/logger/logger.h"

#ifdef USE_ESP32
#include "esphome/components/uart/uart_component_esp_idf.h"
#include <esp_netif.h>
#include <esp_ota_ops.h>
#include <esp_app_desc.h>
#endif

#include "openhvac_hal.h"
#include "modules/boot_banner.h"
#include "factory_data.h"
#include "modules/hvac_config.h"
#include "modules/openhvac_descriptor.h"

#ifndef OPENHVAC_BRAND
#define OPENHVAC_BRAND "unknown"
#endif
#ifndef OPENHVAC_FIRMWARE_VERSION
#define OPENHVAC_FIRMWARE_VERSION "unknown"
#endif
#ifndef OPENHVAC_BOARD_NAME
#define OPENHVAC_BOARD_NAME "openhvac"
#endif

// Immutable binary inventory descriptor embedded directly in .rodata
__attribute__((used, section(".rodata.openhvac_desc")))
static const OpenHvacBinaryDescriptor G_OPENHVAC_DESCRIPTOR = {
    .magic            = OPENHVAC_DESC_MAGIC,
    .struct_version   = 1,
    .hw_family        = 1,
    .flags            = 0,
    .brand            = OPENHVAC_BRAND,
    .firmware_version = OPENHVAC_FIRMWARE_VERSION,
    .git_commit       = OPENHVAC_GIT_COMMIT,
    .build_date       = __DATE__,
    .build_time       = __TIME__,
};

#if defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
#include "esphome/components/api/custom_api_device.h"
#endif

#if defined(USE_ESP32_VARIANT_ESP32)
extern "C" {
uint8_t temprature_sens_read();
}
#endif

namespace esphome {
namespace openhvac_core {

static const char *const TAG = "openhvac.core";

void OpenHVACCore::set_uart_port(int port) {
#ifdef USE_ESP32
  this->bus_monitor_.init(static_cast<uart_port_t>(port));
#endif
}

void OpenHVACCore::set_board_profile(const std::string &name, const std::string &rev) {
  this->compiled_board_name_ = name;
  this->compiled_board_rev_ = rev;
  this->board_name_ = name;

  int maj = 1, min = 0;
  const char *p = rev.c_str();
  while (*p && !isdigit((unsigned char)*p)) p++;
  if (*p && sscanf(p, "%d.%d", &maj, &min) >= 1) {
    this->compiled_rev_major_ = static_cast<uint8_t>(maj);
    this->compiled_rev_minor_ = static_cast<uint8_t>(min);
    this->board_rev_major_ = static_cast<uint8_t>(maj);
    this->board_rev_minor_ = static_cast<uint8_t>(min);
  }
}

void OpenHVACCore::set_hvac_library(const std::string &integration, const std::string &ver) {
  this->hvac_integration_ = integration;
  this->hvac_lib_version_ = ver;
}

void OpenHVACCore::set_diagnostic_tags(const std::string &tags) {
  this->telemetry_.set_diagnostic_tags(tags);
}

static inline int8_t parse_pin_num(const char *str) {
  if (str == nullptr || *str == '\0') return -1;
  while (*str && !isdigit(static_cast<unsigned char>(*str)) && *str != '-') str++;
  if (*str) return static_cast<int8_t>(atoi(str));
  return -1;
}

void OpenHVACCore::set_hardware_pins(const std::string &tx, const std::string &rx,
                                     const std::string &led, const std::string &adc,
                                     const std::string &diag_tx, const std::string &diag_rx) {
  snprintf(this->hvac_tx_pin_str_, sizeof(this->hvac_tx_pin_str_), "%s", tx.c_str());
  snprintf(this->hvac_rx_pin_str_, sizeof(this->hvac_rx_pin_str_), "%s", rx.c_str());
  snprintf(this->status_led_pin_str_, sizeof(this->status_led_pin_str_), "%s", led.c_str());
  snprintf(this->rail_adc_pin_str_, sizeof(this->rail_adc_pin_str_), "%s", adc.c_str());
  snprintf(this->diag_tx_pin_str_, sizeof(this->diag_tx_pin_str_), "%s", diag_tx.c_str());
  snprintf(this->diag_rx_pin_str_, sizeof(this->diag_rx_pin_str_), "%s", diag_rx.c_str());

  this->hvac_tx_pin_ = parse_pin_num(this->hvac_tx_pin_str_);
  this->hvac_rx_pin_ = parse_pin_num(this->hvac_rx_pin_str_);
  this->status_led_pin_ = parse_pin_num(this->status_led_pin_str_);
  this->rail_adc_pin_ = parse_pin_num(this->rail_adc_pin_str_);
  this->diag_tx_pin_ = parse_pin_num(this->diag_tx_pin_str_);
  this->diag_rx_pin_ = parse_pin_num(this->diag_rx_pin_str_);
}

std::string OpenHVACCore::get_hvac_lib_summary() const {
  if (this->hvac_lib_version_.empty() || this->hvac_lib_version_ == "native") {
    return this->hvac_integration_ + " (native)";
  }
  return this->hvac_integration_ + " @" + this->hvac_lib_version_;
}

std::string OpenHVACCore::get_hardware_summary() const {
  if (this->hw_ != nullptr) {
    if (BoardResolver::is_future_revision()) {
      return this->board_name_ + " Rev " + std::to_string(this->board_rev_major_) + "." +
             std::to_string(this->board_rev_minor_) + " [Compat: " + this->hw_->rev_name + " Profile] (" +
             this->identity_source_ + ")";
    }
    return std::string(this->board_name_) + " " + this->hw_->rev_name + " [" + this->hw_->hw_sku + "] (" + this->identity_source_ + ")";
  }
  return this->board_name_ + " Rev " + std::to_string(this->board_rev_major_) + "." + std::to_string(this->board_rev_minor_) + " (" + this->identity_source_ + ")";
}

std::string OpenHVACCore::get_board_rev() const {
  return std::to_string(this->board_rev_major_) + "." + std::to_string(this->board_rev_minor_);
}

const char *OpenHVACCore::get_active_partition() const {
#ifdef USE_ESP32
  const esp_partition_t *running = esp_ota_get_running_partition();
  return running != nullptr ? running->label : "ota_0";
#else
  return "ota_0";
#endif
}

int OpenHVACCore::get_uart_port() const {
#ifdef USE_ESP32
  return static_cast<int>(this->bus_monitor_.get_uart_port());
#else
  return 1;
#endif
}

void OpenHVACCore::init_hardware_identity() {
#ifdef USE_ESP32
  // 1. Resolve active hardware profile from immutable Rainbow Table & Silicon Resolver
  this->hw_ = &BoardResolver::get();
  this->identity_source_ = BoardResolver::get_source();

  // If silicon is completely unprovisioned, return immediately to let setup() stall safely
  if (BoardResolver::is_unprovisioned()) {
    return;
  }

  this->board_rev_major_ = this->hw_->rev_major;
  this->board_rev_minor_ = this->hw_->rev_minor;

  const auto &id = BoardResolver::get_identity();
  char bbuf[16];
  snprintf(bbuf, sizeof(bbuf), "20%02u-W%02u", id.mfg_year, id.mfg_week);
  this->mfg_batch_ = std::string(bbuf);
  this->schema_version_ = id.schema_ver;

  // 2. Read hardware metadata & auth signature via FactoryData abstraction
  uint32_t hw_flags = 0;
  FactoryData::read_calibration(
      this->board_name_,
      this->mfg_batch_,
      this->auth_sig_,
      hw_flags
  );

  // 3. Evaluate true universal hardware compatibility:
  // In a Universal Firmware architecture, the binary supports all board spins in the Rainbow Table.
  // A mismatch only occurs if the physical board revision is newer than the Rainbow Table (future hardware)
  // or outside safe compatibility boundaries.
  if (BoardResolver::is_future_revision()) {
    this->profile_mismatch_ = true;
    ESP_LOGW(TAG, "Hardware revision (%u.%u) is newer than firmware Rainbow Table. Update firmware!",
             this->board_rev_major_, this->board_rev_minor_);
  } else {
    this->profile_mismatch_ = false;
  }
#endif
}

void OpenHVACCore::setup() {
  this->boot_time_ = millis();

#ifdef USE_ESP32
  // 1. Initialize boot diagnostics and silicon lifecycle
  init_boot_diagnostics_early();
  SystemLifecycle::init();

  // 1a. Evaluate failsafe recovery override and autonomous calibration BOOT-pin window
  this->radio_mode_ = ProvisioningGuard::evaluate_boot_window(this->get_status_led_pin_int(), this->radio_mode_);

  // 2. Resolve hardware identity from isolated factory partition (or fallback)
  this->init_hardware_identity();
  if (this->hw_ == nullptr) {
    this->hw_ = &BoardResolver::get();
  }

  // 3a. Stall gate for unprovisioned silicon (halts immediately to protect physical hardware)
  ProvisioningGuard::halt_if_unprovisioned(this->get_status_led_pin_int());

  // 3b. Execute autonomous self-calibration if triggered
  if (this->radio_mode_ == RadioMode::NO_RADIO_CAL) {
    this->cal_result_ = FactoryCalibration::execute_self_calibration(this->hw_, this->get_status_led_pin_int());
  }

  // 3c. Configure dynamic peripherals & power monitor from Rainbow Table
  this->power_monitor_.init(this->hw_);
  if (this->hw_->shifter_en_pin >= 0) {
    openhvac_gpio_set_output(this->hw_->shifter_en_pin);
    openhvac_gpio_write(this->hw_->shifter_en_pin, true);
  }
  float v_cold = this->power_monitor_.sample_voltage();

  // Record cold rail voltage before Wi-Fi radio activates
  g_boot_diag.v_cold_mv = static_cast<uint16_t>(v_cold * 1000.0f);
  g_boot_diag.pcb_major = this->board_rev_major_;
  g_boot_diag.pcb_minor = this->board_rev_minor_;
  g_boot_diag.hw_variant = BoardResolver::get_identity().hw_variant;
  g_boot_diag.identity_crc = BoardResolver::get_identity().crc16;
  if (BoardResolver::is_auto_healed()) {
    g_boot_diag.hal_state = HalSyncState::HEALED_NVS_FROM_EFUSE;
  } else if (BoardResolver::is_bench_mode()) {
    g_boot_diag.hal_state = HalSyncState::FALLBACK_NVS_ONLY;
  } else {
    g_boot_diag.hal_state = HalSyncState::SYNCED_EFUSE_AND_NVS;
  }

  // 4. Resolve hardware UART port dynamically from the ESPHome UART component
  if (this->uart_ != nullptr) {
    auto *idf_uart = static_cast<uart::IDFUARTComponent *>(this->uart_);
    this->bus_monitor_.init(static_cast<uart_port_t>(idf_uart->get_hw_serial_number()));

    // 4a. Load dynamic protocol configuration from user NVS ("hvac_cfg")
    if (HvacConfigManager::load(this->hvac_cfg_)) {
      HvacConfigManager::apply_uart_hardware(this->get_uart_port(), this->hvac_cfg_);
    }
  }
#endif

  // 5. Hook climate state callback for passive bus activity detection & decoded telemetry
  if (this->climate_ != nullptr) {
    this->climate_->add_on_state_callback([this](climate::Climate &c) {
      this->notify_ac_bus_detected();
      this->mark_activity();
      this->on_climate_state_change(c);
    });
  }

#ifdef USE_LOG_LISTENERS
  // 6. Register log callback to mirror HVAC driver library logs when verbose debug is ON
  if (logger::global_logger != nullptr) {
    logger::global_logger->add_log_callback(
        this, [](void *self, uint8_t level, const char *tag, const char *message, size_t message_len) {
          static_cast<OpenHVACCore *>(self)->on_log_message(level, tag, message, message_len);
        });
  }
#endif

  // 7. Print unified OpenHVAC Diagnostic & Identity Banner
  this->dump_boot_banner(false);
}

void OpenHVACCore::notify_ac_bus_detected() {
  if (!g_boot_diag.ac_bus_detected) {
    g_boot_diag.ac_bus_detected = true;
    g_boot_diag.ac_response_ms = static_cast<uint16_t>(millis() - this->boot_time_);
    finalize_boot_diagnostics();
    BootBanner::dump_hvac_connected(*this, this->diag_stream_.is_client_connected() ? &this->diag_stream_ : nullptr);
  }
}

void OpenHVACCore::dump_boot_banner(bool is_tcp) {
  if (is_tcp) {
    BootBanner::dump(*this, &this->diag_stream_);
  } else {
    BootBanner::dump(*this, nullptr);
  }
}

void OpenHVACCore::loop() {
  uint32_t now = millis();
  if (this->last_loop_iteration_ms_ > 0) {
    this->last_loop_time_ms_ = now - this->last_loop_iteration_ms_;
    if (this->last_loop_time_ms_ > this->max_loop_time_ms_) {
      this->max_loop_time_ms_ = this->last_loop_time_ms_;
    }
  }
  this->last_loop_iteration_ms_ = now;

#ifdef USE_ESP32
  // Check Wi-Fi state for RF voltage dip capture and diagnostic TCP server startup
  if (!this->post_rf_sampled_ && wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected()) {
    this->post_rf_sampled_ = true;
    g_boot_diag.wifi_assoc_ms = static_cast<uint16_t>(millis() - this->boot_time_);
    g_boot_diag.initial_rssi = static_cast<int8_t>(wifi::global_wifi_component->wifi_rssi());
    g_boot_diag.v_post_rf_mv = static_cast<uint16_t>(this->power_monitor_.sample_voltage() * 1000.0f);
    g_boot_diag.v_max_dip_mv = static_cast<int16_t>(g_boot_diag.v_cold_mv) - static_cast<int16_t>(g_boot_diag.v_post_rf_mv);

    this->diag_stream_.init(ports::DIAG_STREAM);

    // Proudly announce Wi-Fi connection and output machine-parseable marker on UART0
    BootBanner::dump_wifi_connected(*this, nullptr);
  }

  this->diag_stream_.poll([this](DiagStream &stream) {
    BootBanner::dump(*this, &stream);
    this->telemetry_.get_flight_log().dump_to(stream);
    this->bus_monitor_.dump_history_to(stream);
  });

  // Stream live bus sniffer packets to active client
  if (this->diag_stream_.is_client_connected()) {
    this->bus_monitor_.drain_to(this->diag_stream_);
  }

  // Periodic Silicon Health Telemetry (Heap, Stack, Rails)
  // Only emitted when Verbose Debug Logging is enabled in Home Assistant
  if (this->verbose_debug_) {
    if (now - this->last_health_dump_ms_ >= timeouts::PERIODIC_HEALTH_DUMP_MS) {
      this->last_health_dump_ms_ = now;
      BootBanner::dump_health_telemetry(*this, &this->diag_stream_, true);
    }
  }

  // Poll runtime to mark boot as stable after 30 seconds of uptime and reset unstable reboot counter
  // Image is only marked valid if there are no profile mismatches or active power rail faults
  bool is_hardware_safe = !this->is_profile_mismatch() && !this->power_monitor_.is_fault();
  SystemLifecycle::poll_runtime(millis() - this->boot_time_, is_hardware_safe);

  // Dynamic polarity self-healing watchdog (autonomously solves inverted HVAC lines e.g. Hisense)
  if (!this->auto_invert_tested_ && this->bus_monitor_.is_polarity_inverted(this->boot_time_)) {
    this->auto_invert_tested_ = true;
    ESP_LOGW(TAG, "AUTONOMOUS PROBE: Excessive framing errors detected on bus. Toggling UART polarity...");
    HvacConfigManager::apply_inversion(this->get_uart_port(), true, true);
    this->hvac_cfg_.inv_rx = 1;
    this->hvac_cfg_.inv_tx = 1;
    HvacConfigManager::save(this->hvac_cfg_);
  }

  this->bus_monitor_.poll();
#endif
}

void OpenHVACCore::set_verbose_debug(bool enable) {
  if (this->verbose_debug_ == enable) {
    return;
  }
  this->verbose_debug_ = enable;

  char buf[128];
  snprintf(buf, sizeof(buf),
           "\r\n[OPENHVAC:DEBUG] state=%s logger=%s telemetry=%s\r\n",
           enable ? "ON" : "OFF",
           enable ? "DEBUG" : "INFO",
           enable ? "10s" : "DISABLED");

  fputs(buf, stdout);
  fflush(stdout);
  if (this->diag_stream_.is_client_connected()) {
    this->diag_stream_.send(buf);
  }
}

void OpenHVACCore::snoop_tx(const uint8_t *data, size_t len) {
  this->bus_monitor_.record_frame(BusDirection::TX, data, len);
  if (this->verbose_debug_) {
    this->telemetry_.log_uart_frame("TX ->", data, len);
  }
}

void OpenHVACCore::snoop_rx(const uint8_t *data, size_t len) {
  this->notify_ac_bus_detected();
  this->bus_monitor_.record_frame(BusDirection::RX, data, len);
  if (this->verbose_debug_) {
    this->telemetry_.log_uart_frame("RX <-", data, len);
  }
}

void OpenHVACCore::on_climate_state_change(climate::Climate &c) {
  this->telemetry_.format_climate_state(c, this->diag_stream_, this->verbose_debug_);
}

void OpenHVACCore::on_log_message(uint8_t level, const char *tag, const char *message, size_t message_len) {
  this->telemetry_.intercept_log_message(level, tag, message, message_len, this->diag_stream_, this->verbose_debug_);
}

DiagnosticTelemetrySnapshot OpenHVACCore::sample_diagnostic_telemetry() {
  DiagnosticTelemetrySnapshot snap;

  // 1. Silicon Identity & Factory NVS
  snap.auth_sig = this->auth_sig_.c_str();
  snap.is_signed = !this->auth_sig_.empty();
  snap.identity_source = this->identity_source_.c_str();
  snap.mfg_batch = this->mfg_batch_.c_str();

  const SiliconIdentity &id = BoardResolver::get_identity();
  snprintf(snap.mfg_year_week, sizeof(snap.mfg_year_week), "20%02u-W%02u", id.mfg_year, id.mfg_week);
  snprintf(snap.identity_crc, sizeof(snap.identity_crc), "0x%04X", id.crc16);

  snap.board_name = this->board_name_.c_str();
  snprintf(snap.board_rev, sizeof(snap.board_rev), "%s", this->get_board_rev().c_str());
  snap.hw_sku = this->get_hw_sku();

  // 2. Firmware Build & Git Versioning
  snap.firmware_version = this->firmware_version_.c_str();
  snprintf(snap.commit, sizeof(snap.commit), "%s", this->get_short_sha().c_str());
  snap.branch = OPENHVAC_GIT_BRANCH;
  snap.active_slot = this->get_active_partition();
  snprintf(snap.driver_lib, sizeof(snap.driver_lib), "%s", this->get_hvac_lib_summary().c_str());

  // 3. Physical HVAC Comm Bus
  snap.protocol_port = this->hw_ ? this->hw_->rev_name : "";
  snap.cable_disconnected = this->bus_monitor_.is_bus_silent();
  snap.polarity_reversed = this->bus_monitor_.is_polarity_inverted(this->boot_time_);
  snap.framing_errors = this->bus_monitor_.get_framing_errors();
  snap.parity_errors = this->bus_monitor_.get_parity_errors();

  // 4. Power & Analog Health
  snap.supply_voltage = this->power_monitor_.sample_voltage();
  snap.power_fault = this->power_monitor_.is_fault();
  snap.v_cold_mv = g_boot_diag.v_cold_mv;
  snap.voltage_dip_mv = g_boot_diag.v_max_dip_mv;
  snap.adc_divider = this->power_monitor_.get_divider();
#if defined(USE_ESP32_VARIANT_ESP32)
  uint8_t raw_temp = temprature_sens_read();
  if (raw_temp != 128) {
    snap.internal_temp_c = (raw_temp - 32) / 1.8f;
  }
#endif

  // 5. Silicon Stability & Lifecycle
  snap.boot_count = SystemLifecycle::get_boot_count();
  snap.brownouts = SystemLifecycle::get_brownout_count();
  snap.unstable_boots = SystemLifecycle::get_unstable_reboot_count();
  snap.reset_reason = SystemLifecycle::get_reset_reason();
  snap.profile_mismatch = this->is_profile_mismatch();

  // 6. Network & System Headroom
#ifdef USE_ESP32
  snap.free_heap_kb = esp_get_free_heap_size() / 1024.0f;
  snap.min_heap_kb = esp_get_minimum_free_heap_size() / 1024.0f;
#endif
  snap.wifi_rssi = system_info::get_wifi_rssi();
  snap.uptime_s = millis() / 1000;

  return snap;
}

void OpenHVACCore::send_telemetry_event() {
#if defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
  if (api::global_api_server == nullptr || !api::global_api_server->is_connected()) {
    return;
  }

  uint32_t now = millis();
  if (now - this->last_telemetry_req_ms_ < 1000) {
    return;  // Rate-limiting: ignore duplicate requests faster than 1 second
  }
  this->last_telemetry_req_ms_ = now;

  DiagnosticTelemetrySnapshot snap = this->sample_diagnostic_telemetry();
  char json_buf[1024];
  if (snap.to_json(json_buf, sizeof(json_buf)) == 0) {
    ESP_LOGE(TAG, "Failed to serialize telemetry JSON buffer");
    return;
  }

  api::CustomAPIDevice capi;
  capi.fire_homeassistant_event("esphome.openhvac_telemetry_event", {
    {"mac", get_mac_address_pretty()},
    {"data", json_buf}
  });

  ESP_LOGI(TAG, "Dispatched compact telemetry event to Home Assistant");
#endif
}

void OpenHVACCore::set_hvac_baud(uint32_t baud) {
  this->hvac_cfg_.baud = baud;
  HvacConfigManager::apply_uart_hardware(this->get_uart_port(), this->hvac_cfg_);
  HvacConfigManager::save(this->hvac_cfg_);
}

void OpenHVACCore::set_hvac_polarity(bool inv_rx, bool inv_tx) {
  this->hvac_cfg_.inv_rx = inv_rx ? 1 : 0;
  this->hvac_cfg_.inv_tx = inv_tx ? 1 : 0;
  HvacConfigManager::apply_inversion(this->get_uart_port(), inv_rx, inv_tx);
  HvacConfigManager::save(this->hvac_cfg_);
}

void OpenHVACCore::set_hvac_parity(uint8_t parity) {
  this->hvac_cfg_.parity = parity;
  HvacConfigManager::apply_uart_hardware(this->get_uart_port(), this->hvac_cfg_);
  HvacConfigManager::save(this->hvac_cfg_);
}

bool OpenHVACCore::reconfigure_hvac(const std::string &recipe, uint8_t recipe_ver, uint32_t baud,
                                    uint8_t parity, uint8_t stop_bits, uint8_t inv_rx, uint8_t inv_tx,
                                    uint16_t poll_ms) {
  this->hvac_cfg_.set_recipe_name(recipe);
  this->hvac_cfg_.recipe_ver = (recipe_ver != 0) ? recipe_ver : CURRENT_RECIPE_VER;
  this->hvac_cfg_.baud = baud;
  this->hvac_cfg_.parity = parity;
  this->hvac_cfg_.stop_bits = stop_bits;
  this->hvac_cfg_.inv_rx = inv_rx;
  this->hvac_cfg_.inv_tx = inv_tx;
  this->hvac_cfg_.poll_ms = poll_ms;

  bool ok = HvacConfigManager::apply_uart_hardware(this->get_uart_port(), this->hvac_cfg_);
  HvacConfigManager::save(this->hvac_cfg_);
  return ok;
}

bool OpenHVACCore::reconfigure_hvac(const std::string &driver, uint32_t baud, uint8_t parity, uint8_t stop_bits,
                                    uint8_t inv_rx, uint8_t inv_tx, uint16_t poll_ms,
                                    const std::string &slug, uint32_t cfg_crc) {
  (void) cfg_crc;
  std::string target_recipe = !slug.empty() ? slug : driver;
  return this->reconfigure_hvac(target_recipe, CURRENT_RECIPE_VER, baud, parity, stop_bits, inv_rx, inv_tx, poll_ms);
}

void OpenHVACCore::reset_hvac_config() {
  HvacConfigManager::reset_defaults();
  this->hvac_cfg_ = HvacProtocolConfig{};
  HvacConfigManager::apply_uart_hardware(this->get_uart_port(), this->hvac_cfg_);
}

}  // namespace openhvac_core
}  // namespace esphome
