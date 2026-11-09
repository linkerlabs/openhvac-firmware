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
#include <mdns.h>
#endif

#include "openhvac_hal.h"
#include "boot_banner.h"
#include "factory_nvs.h"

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

void OpenHVACCore::set_hardware_pins(const std::string &tx, const std::string &rx,
                                     const std::string &led, const std::string &adc,
                                     const std::string &diag_tx, const std::string &diag_rx) {
  this->hvac_tx_pin_ = tx;
  this->hvac_rx_pin_ = rx;
  this->status_led_pin_ = led;
  this->rail_adc_pin_ = adc;
  this->diag_tx_pin_ = diag_tx;
  this->diag_rx_pin_ = diag_rx;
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

std::string OpenHVACCore::get_elf_sha256() const {
#ifdef USE_ESP32
  char sha_buf[buffers::SHA256_HEX_LEN] = {0};
  if (esp_app_get_elf_sha256(sha_buf, sizeof(sha_buf)) > 0) {
    return std::string(sha_buf);
  }
#endif
  return "";
}

std::string OpenHVACCore::get_short_sha() const {
  std::string sha = this->get_elf_sha256();
  return sha.length() >= 8 ? sha.substr(0, 8) : "unknown";
}

void OpenHVACCore::init_linkerlabs_mdns() {
#ifdef USE_ESP32
  if (this->mdns_initialized_) {
    return;
  }

  const char *active_slot = this->get_active_partition();
  std::string mac_str = get_mac_address_pretty();
  std::string hw_rev_str = this->get_board_rev();
  const char *sku = this->get_hw_sku();
  std::string short_sha = this->get_short_sha();

  // Atomically construct RFC 6763 compliant TXT metadata (keys <= 9 chars)
  mdns_txt_item_t txt_items[] = {
      {mdns::txt::MAC, mac_str.c_str()},
      {mdns::txt::MODEL, "openhvac"},
      {mdns::txt::HW_REV, hw_rev_str.c_str()},
      {mdns::txt::HW_SKU, sku},
      {mdns::txt::BRAND, this->brand_.c_str()},
      {mdns::txt::VERSION, this->firmware_version_.c_str()},
      {mdns::txt::SLOT, active_slot},
      {mdns::txt::ACTIVE_SLOT, active_slot},
      {mdns::txt::SHA, short_sha.c_str()},
      {mdns::txt::API_PORT, ports::ESPHOME_API_STR},
      {mdns::txt::DIAG_PORT, ports::DIAG_STREAM_STR},
  };
  const size_t num_items = sizeof(txt_items) / sizeof(txt_items[0]);

  // Clean stale instances (e.g. following Wi-Fi re-association)
  mdns_service_remove(mdns::SERVICE_LINKERLABS, mdns::PROTO_TCP);
  mdns_service_remove(mdns::SERVICE_OPENHVAC, mdns::PROTO_TCP);

  // Primary Fleet Service: _linkerlabs._tcp (Port 3232 - ESPHome Native OTA v2)
  esp_err_t err = mdns_service_add(nullptr, mdns::SERVICE_LINKERLABS, mdns::PROTO_TCP, ports::ESPHOME_OTA, txt_items, num_items);
  if (err != ESP_OK) {
    static uint32_t last_warn_ms = 0;
    uint32_t now = millis();
    if (now - last_warn_ms >= 5000) {
      last_warn_ms = now;
      ESP_LOGW(TAG, "mdns_service_add(%s) failed: %s (will retry)", mdns::SERVICE_LINKERLABS, esp_err_to_name(err));
      if (this->diag_stream_.is_client_connected()) {
        char err_msg[128];
        snprintf(err_msg, sizeof(err_msg), "[mDNS] Register %s failed: %s (retrying)\r\n", mdns::SERVICE_LINKERLABS, esp_err_to_name(err));
        this->diag_stream_.send(err_msg);
      }
    }
    return;
  }

  // Secondary Product Service: _openhvac._tcp (Port 3232 - ESPHome Native OTA v2)
  mdns_service_add(nullptr, mdns::SERVICE_OPENHVAC, mdns::PROTO_TCP, ports::ESPHOME_OTA, txt_items, num_items);

  this->mdns_initialized_ = true;
  ESP_LOGI(TAG, "LinkerLabs mDNS advertised (_linkerlabs._tcp:%u, slot: %s, sha: %s, diag: %u)",
           ports::ESPHOME_OTA, active_slot, short_sha.c_str(), ports::DIAG_STREAM);
  if (this->diag_stream_.is_client_connected()) {
    char ok_msg[128];
    snprintf(ok_msg, sizeof(ok_msg), "[mDNS] Registered %s:%u (slot: %s, sha: %s)\r\n",
             mdns::SERVICE_LINKERLABS, ports::ESPHOME_OTA, active_slot, short_sha.c_str());
    this->diag_stream_.send(ok_msg);
  }
#endif
}

int OpenHVACCore::get_uart_port() const {
#ifdef USE_ESP32
  return static_cast<int>(this->bus_monitor_.get_uart_port());
#else
  return 1;
#endif
}

std::string OpenHVACCore::get_ip_address() const {
#ifdef USE_NETWORK
  if (network::is_connected()) {
    auto addrs = network::get_ip_addresses();
    for (const auto &addr : addrs) {
      if (addr.is_set() && addr.is_ip4()) {
        char buf[network::IP_ADDRESS_BUFFER_SIZE];
        addr.str_to(buf);
        return std::string(buf);
      }
    }
  }
#endif
#ifdef USE_ESP32
  esp_netif_t *ap_netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  if (ap_netif != nullptr) {
    esp_netif_ip_info_t ip_info;
    if (esp_netif_get_ip_info(ap_netif, &ip_info) == ESP_OK && ip_info.ip.addr != 0) {
      char buf[32];
      snprintf(buf, sizeof(buf), IPSTR " (AP Mode)", IP2STR(&ip_info.ip));
      return std::string(buf);
    }
  }
#endif
  return "Offline / Connecting...";
}

std::string OpenHVACCore::get_wifi_ssid() const {
#if defined(USE_WIFI)
  if (wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected()) {
    std::array<char, wifi::SSID_BUFFER_SIZE> buf{};
    const char *ssid = wifi::global_wifi_component->wifi_ssid_to(buf);
    return (ssid != nullptr && ssid[0] != '\0') ? std::string(ssid) : "Unknown";
  }
#endif
  return "Disconnected";
}

int8_t OpenHVACCore::get_wifi_rssi() const {
#if defined(USE_WIFI)
  if (wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected()) {
    return wifi::global_wifi_component->wifi_rssi();
  }
#endif
  return -127;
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

  // 2. Read calibration & board identity via FactoryNVS abstraction
  float dummy_divider = 2.0f;
  FactoryNVS::read_calibration(this->board_name_, this->cal_vref_mv_, dummy_divider, this->mfg_batch_);

  // Check for OTA firmware / major hardware profile mismatch
  if (this->board_name_ != this->compiled_board_name_ ||
      this->board_rev_major_ != this->compiled_rev_major_) {
    this->profile_mismatch_ = true;
    ESP_LOGE(TAG, "CRITICAL: Firmware target (%s Rev %u.x) does NOT match physical board (%s Rev %u.x)!",
             this->compiled_board_name_.c_str(), this->compiled_rev_major_,
             this->board_name_.c_str(), this->board_rev_major_);
  }
#endif
}

void OpenHVACCore::setup() {
  this->boot_time_ = millis();

#ifdef USE_ESP32
  // 1. Initialize boot diagnostics early
  init_boot_diagnostics_early();

  // 1a. Initialize or validate RTC memory
  if (rtc_store.magic != OPENHVAC_RTC_MAGIC) {
    rtc_store.magic = OPENHVAC_RTC_MAGIC;
    rtc_store.brownout_count = 0;
    rtc_store.boot_count = 0;
  }
  rtc_store.boot_count++;

  // 2. Decode the silicon reset reason
  esp_reset_reason_t reason = esp_reset_reason();
  switch (reason) {
    case ESP_RST_POWERON:   this->reset_reason_str_ = "Power On"; break;
    case ESP_RST_BROWNOUT:  
      this->reset_reason_str_ = "Supply Brownout"; 
      rtc_store.brownout_count++;
      break;
    case ESP_RST_TASK_WDT:  this->reset_reason_str_ = "Task Watchdog"; break;
    case ESP_RST_INT_WDT:   this->reset_reason_str_ = "Interrupt Watchdog"; break;
    case ESP_RST_PANIC:     this->reset_reason_str_ = "Software Crash (Panic)"; break;
    case ESP_RST_SW:        this->reset_reason_str_ = "Software Reboot"; break;
    default:                this->reset_reason_str_ = "Other (" + std::to_string(reason) + ")"; break;
  }

  // 3. Resolve hardware identity from isolated factory partition (or fallback)
  this->init_hardware_identity();
  if (this->hw_ == nullptr) {
    this->hw_ = &BoardResolver::get();
  }

  // 3a. Stall gate for unprovisioned silicon (halts immediately to protect hardware)
  if (BoardResolver::is_unprovisioned()) {
    fputs("\n"
"======================================================================\n"
" [CRITICAL ERROR] UNPROVISIONED SILICON DETECTED!\n"
" Neither eFuse OTP (BLK3) nor Factory NVS (factory_cal) is initialized.\n"
" Hardware profile is unknown. System halted to protect hardware.\n"
"\n"
" ACTION REQUIRED:\n"
"   Flash the board NVS partition before booting:\n"
"   python build.py --nvs rev1_0\n"
"   esptool.py write_flash 0xf000 dist/openhvac-rev1_0.factory_nvs.bin\n"
"======================================================================\n\n", stdout);

    uint8_t led_pin = 2;
    openhvac_gpio_set_output(led_pin);
    while (true) {
      for (int i = 0; i < 25; i++) {
        openhvac_gpio_write(led_pin, true);
        openhvac_delay_ms(100);
        openhvac_gpio_write(led_pin, false);
        openhvac_delay_ms(100);
      }
      fputs("[HALT] System waiting for NVS provisioning at partition 0xf000...\n", stdout);
      fflush(stdout);
    }
  }

  // 3b. Configure dynamic peripherals & power monitor from Rainbow Table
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
#ifdef USE_ESP32
  // Check Wi-Fi state for RF voltage dip capture and diagnostic TCP server startup
  if (!this->post_rf_sampled_ && wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected()) {
    this->post_rf_sampled_ = true;
    g_boot_diag.wifi_assoc_ms = static_cast<uint16_t>(millis() - this->boot_time_);
    g_boot_diag.initial_rssi = static_cast<int8_t>(wifi::global_wifi_component->wifi_rssi());
    g_boot_diag.v_post_rf_mv = static_cast<uint16_t>(this->power_monitor_.sample_voltage() * 1000.0f);
    g_boot_diag.v_max_dip_mv = static_cast<int16_t>(g_boot_diag.v_cold_mv) - static_cast<int16_t>(g_boot_diag.v_post_rf_mv);

    this->diag_stream_.init(ports::DIAG_STREAM);

    // Initialize LinkerLabs mDNS advertisement
    this->init_linkerlabs_mdns();

    // Proudly announce Wi-Fi connection and output machine-parseable marker on UART0
    BootBanner::dump_wifi_connected(*this, nullptr);
  }

  // Reset mDNS state on Wi-Fi disconnect so service re-announces cleanly upon reconnection
  if (wifi::global_wifi_component != nullptr && !wifi::global_wifi_component->is_connected()) {
    this->mdns_initialized_ = false;
  }

  // Ensure mDNS advertisement is active if network stack delayed initialization
  if (!this->mdns_initialized_ && wifi::global_wifi_component != nullptr && wifi::global_wifi_component->is_connected()) {
    this->init_linkerlabs_mdns();
  }

  this->diag_stream_.poll([this](DiagStream &stream) {
    BootBanner::dump(*this, &stream);
    this->bus_monitor_.dump_history_to(stream);
  });

  // Stream live bus sniffer packets to active client
  if (this->diag_stream_.is_client_connected()) {
    this->bus_monitor_.drain_to(this->diag_stream_);
  }

  // Periodic Silicon Health Telemetry (Heap, Stack, Rails)
  // Only emitted when Verbose Debug Logging is enabled in Home Assistant
  uint32_t now = millis();
  if (this->verbose_debug_) {
    if (now - this->last_health_dump_ms_ >= timeouts::PERIODIC_HEALTH_DUMP_MS) {
      this->last_health_dump_ms_ = now;
      BootBanner::dump_health_telemetry(*this, &this->diag_stream_, true);
    }
  }

  this->bus_monitor_.poll();
#endif
}

uint32_t OpenHVACCore::get_boot_count() const {
#ifdef USE_ESP32
  return rtc_store.boot_count;
#else
  return 1;
#endif
}

uint32_t OpenHVACCore::get_brownout_count() const {
#ifdef USE_ESP32
  return rtc_store.brownout_count;
#else
  return 0;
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

static void log_uart_frame_hex(const char *direction, const uint8_t *data, size_t len) {
  if (data == nullptr || len == 0) return;
  char hex_buf[160];
  size_t offset = 0;
  for (size_t i = 0; i < len && offset + 4 < sizeof(hex_buf); i++) {
    offset += snprintf(hex_buf + offset, sizeof(hex_buf) - offset, "%02X ", data[i]);
  }
  ESP_LOGD("openhvac.uart", "%s [%zuB]: %s", direction, len, hex_buf);
}

void OpenHVACCore::snoop_tx(const uint8_t *data, size_t len) {
  this->bus_monitor_.record_frame(BusDirection::TX, data, len);
  if (this->verbose_debug_) {
    log_uart_frame_hex("TX ->", data, len);
  }
}

void OpenHVACCore::snoop_rx(const uint8_t *data, size_t len) {
  this->notify_ac_bus_detected();
  this->bus_monitor_.record_frame(BusDirection::RX, data, len);
  if (this->verbose_debug_) {
    log_uart_frame_hex("RX <-", data, len);
  }
}

void OpenHVACCore::on_climate_state_change(climate::Climate &c) {
  char cur_temp[16];
  if (!std::isnan(c.current_temperature)) {
    snprintf(cur_temp, sizeof(cur_temp), "%.1f°C", c.current_temperature);
  } else {
    snprintf(cur_temp, sizeof(cur_temp), "--°C");
  }

  char target_temp[16];
  if (!std::isnan(c.target_temperature)) {
    snprintf(target_temp, sizeof(target_temp), "%.1f°C", c.target_temperature);
  } else {
    snprintf(target_temp, sizeof(target_temp), "--°C");
  }

  const char *fan_str = c.fan_mode.has_value() ?
      LOG_STR_ARG(climate::climate_fan_mode_to_string(*c.fan_mode)) : "AUTO";

  char buf[256];
  snprintf(buf, sizeof(buf),
           "[+%06.3fs] [HVAC-STATE] Mode: %s | Action: %s | Target: %s | Room: %s | Fan: %s | Swing: %s\r\n",
           millis() / 1000.0f,
           LOG_STR_ARG(climate::climate_mode_to_string(c.mode)),
           LOG_STR_ARG(climate::climate_action_to_string(c.action)),
           target_temp,
           cur_temp,
           fan_str,
           LOG_STR_ARG(climate::climate_swing_mode_to_string(c.swing_mode)));

  if (this->diag_stream_.is_client_connected()) {
    this->diag_stream_.send(buf);
  }

  if (this->verbose_debug_) {
    ESP_LOGD("openhvac.climate", "%s", buf + 11);
  }
}

void OpenHVACCore::on_log_message(uint8_t level, const char *tag, const char *message, size_t message_len) {
  if (!this->verbose_debug_ || !this->diag_stream_.is_client_connected()) {
    return;
  }
  if (tag == nullptr || message == nullptr || message_len == 0) {
    return;
  }

  static bool in_log_callback = false;
  if (in_log_callback) {
    return;
  }

  // Exclude our own tags to prevent recursion
  if (strncmp(tag, "openhvac", 8) == 0) {
    return;
  }

  // Filter for HVAC integration driver tags
  bool is_hvac = (strstr(tag, "cn105") != nullptr ||
                  strstr(tag, "daikin") != nullptr ||
                  strstr(tag, "midea") != nullptr ||
                  strstr(tag, "panasonic") != nullptr ||
                  strstr(tag, "hisense") != nullptr ||
                  strstr(tag, "climate") != nullptr);

  if (is_hvac) {
    in_log_callback = true;
    char buf[280];
    int len = snprintf(buf, sizeof(buf), "[+%06.3fs] [HVAC-LIB] (%s) %.*s\r\n",
                       millis() / 1000.0f, tag, static_cast<int>(std::min(message_len, sizeof(buf) - 64)), message);
    if (len > 0) {
      this->diag_stream_.send(reinterpret_cast<const uint8_t *>(buf), static_cast<size_t>(len));
    }
    in_log_callback = false;
  }
}

}  // namespace openhvac_core
}  // namespace esphome
