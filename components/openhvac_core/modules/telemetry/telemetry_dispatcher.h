#pragma once

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <string>
#include <cmath>
#include "../../openhvac_config.h"
#include "../hvac/hvac_config.h"
#include "../utils/system_info.h"
#include "../lifecycle/system_evaluator.h"
#include "../utils/bounded_json_writer.h"

namespace esphome {
namespace openhvac_core {

class OpenHVACCore;

/// Converts compiler __DATE__ ("Mmm dd yyyy") and __TIME__ ("hh:mm:ss")
/// into a Unix epoch timestamp at compile time with zero runtime or cache overhead.
constexpr uint32_t parse_build_epoch(const char *date, const char *time) {
  if (!date || !time) return 0;
  uint32_t month = 1;
  if (date[0] == 'J' && date[1] == 'a' && date[2] == 'n') month = 1;
  else if (date[0] == 'F' && date[1] == 'e' && date[2] == 'b') month = 2;
  else if (date[0] == 'M' && date[1] == 'a' && date[2] == 'r') month = 3;
  else if (date[0] == 'A' && date[1] == 'p' && date[2] == 'r') month = 4;
  else if (date[0] == 'M' && date[1] == 'a' && date[2] == 'y') month = 5;
  else if (date[0] == 'J' && date[1] == 'u' && date[2] == 'n') month = 6;
  else if (date[0] == 'J' && date[1] == 'u' && date[2] == 'l') month = 7;
  else if (date[0] == 'A' && date[1] == 'u' && date[2] == 'g') month = 8;
  else if (date[0] == 'S' && date[1] == 'e' && date[2] == 'p') month = 9;
  else if (date[0] == 'O' && date[1] == 'c' && date[2] == 't') month = 10;
  else if (date[0] == 'N' && date[1] == 'o' && date[2] == 'v') month = 11;
  else if (date[0] == 'D' && date[1] == 'e' && date[2] == 'c') month = 12;

  uint32_t day = (date[4] == ' ' ? 0 : static_cast<uint32_t>(date[4] - '0') * 10) +
                 static_cast<uint32_t>(date[5] - '0');
  uint32_t year = static_cast<uint32_t>(date[7] - '0') * 1000 +
                  static_cast<uint32_t>(date[8] - '0') * 100 +
                  static_cast<uint32_t>(date[9] - '0') * 10 +
                  static_cast<uint32_t>(date[10] - '0');

  uint32_t hour = static_cast<uint32_t>(time[0] - '0') * 10 + static_cast<uint32_t>(time[1] - '0');
  uint32_t min = static_cast<uint32_t>(time[3] - '0') * 10 + static_cast<uint32_t>(time[4] - '0');
  uint32_t sec = static_cast<uint32_t>(time[6] - '0') * 10 + static_cast<uint32_t>(time[7] - '0');

  int32_t y = static_cast<int32_t>(year) - (month <= 2 ? 1 : 0);
  int32_t era = (y >= 0 ? y : y - 399) / 400;
  uint32_t yoe = static_cast<uint32_t>(y - era * 400);
  uint32_t doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  uint32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  int32_t days = era * 146097 + static_cast<int32_t>(doe) - 719468;

  return static_cast<uint32_t>(days) * 86400U + hour * 3600U + min * 60U + sec;
}

// 1. Static Invariant Identity Slice (~310B)
// Polled strictly ONCE at boot / connection handshake. Never periodically polled.
struct StaticTelemetrySlice {
  const char *brand{"generic"};
  const char *firmware_version{"unknown"};
  char commit[16]{"unknown"};
  const char *branch{"main"};
  const char *hvac_integration{"generic"};
  const char *hvac_lib_version{""};
  uint8_t recipe_caps{RECIPE_CAP_LAYERED};  // bit0 LAYERED, bit1 UART_FORMAT
  uint16_t contract_version{HA_CONTRACT_VERSION};  // HA contract revision (contract/ha_contract.json)
  const char *board_name{identity::CANONICAL_PROJECT_NAME};
  const char *board_rev{""};  // "MAJOR.MINOR" of the resolved board revision
  uint8_t hw_sku{0};
  const char *identity_status{"unsigned"};  // "signed", "unsigned", "unknown_revision"
  const char *auth_sig{""};
  uint8_t identity_source{0};  // 1 = eFuse, 2 = factory_data, 3 = unprovisioned
  bool rev_conflict{false};    // eFuse and factory_data revisions disagree (eFuse wins)
  const char *mfg_batch{""};
  float adc_divider{2.0f};
  uint16_t v_cold_mv{3300};
  uint16_t v_post_rf_mv{0};
  const char *reset_reason{"Unknown"};
  uint32_t boot_count{0};
  uint32_t build_time{0};

  static StaticTelemetrySlice capture(const OpenHVACCore &core);
  static StaticTelemetrySlice capture(const OpenHVACCore &core, const SystemVerdict &v);

  template <typename W>
  void serialize(W &w) const {
    w.put("brand", this->brand);
    w.put("firmware_version", this->firmware_version);
    w.put("commit", this->commit);
    w.put("branch", this->branch);
    w.put("hvac_integration", this->hvac_integration);
    if (this->hvac_lib_version && this->hvac_lib_version[0] != '\0') {
      w.put("hvac_lib_version", this->hvac_lib_version);
    }
    w.put("recipe_caps", this->recipe_caps);
    w.put("contract_version", this->contract_version);
    w.put("board_name", this->board_name);
    w.put("board_rev", this->board_rev);
    w.put("hw_sku", this->hw_sku);
    w.put("identity_status", this->identity_status);
    if (this->auth_sig && this->auth_sig[0] != '\0') {
      w.put("auth_sig", this->auth_sig);
    }
    w.put("identity_source", this->identity_source);
    if (this->rev_conflict) {
      w.put("rev_conflict", true);
    }
    w.put("mfg_batch", this->mfg_batch);
    w.put("adc_divider", this->adc_divider);
    w.put("v_cold_mv", this->v_cold_mv);
    if (this->v_post_rf_mv > 0) {
      w.put("v_post_rf_mv", this->v_post_rf_mv);
    }
    w.put("reset_reason", this->reset_reason);
    w.put("boot_count", this->boot_count);
    w.put("build_time", this->build_time);
  }
};

// 2. Real-Time Operational Telemetry Slice (~270B)
// Polled periodically by Home Assistant (1.0s in REAL/focused mode, 5.0s in ECO mode).
struct LiveTelemetrySlice {
  // Power Domain
  float supply_voltage{3.3f};
  int32_t voltage_dip_mv{0};
  uint16_t peak_noise_mv{0};
  const char *power_status{"nominal"};
  bool power_fault{false};

  // HVAC Bus Domain
  const char *bus_status{"synced"};
  bool cable_disconnected{false};
  bool polarity_reversed{false};
  bool hvac_online{false};
  uint16_t latency_ms{0};
  uint32_t framing_errors{0};
  uint32_t parity_errors{0};
  const char *recipe{""};          // Active recipe id, "" on the compiled base
  const char *recipe_src{"compiled"};
  uint8_t recipe_ovr{0};           // HA layout: bit0 baud .. bit4 inv_tx
  uint8_t uart_cfg{0};             // Effective: bit0 inv_rx, bit1 inv_tx, bit2-3 parity, bit4 2 stop bits
  uint32_t baud{9600};
  bool official_build{false};

  // System Domain
  float free_heap_kb{0.0f};
  float min_heap_kb{0.0f};
  float free_block_kb{0.0f};
  uint8_t heap_frag_pct{0};
  float internal_temp_c{NAN};
  int8_t wifi_rssi{-127};
  uint32_t uptime_s{0};

  static LiveTelemetrySlice capture(const OpenHVACCore &core);
  static LiveTelemetrySlice capture(const OpenHVACCore &core, const SystemVerdict &v);

  template <typename W>
  void serialize(W &w) const {
    w.put("supply_voltage", this->supply_voltage);
    w.put("voltage_dip_mv", this->voltage_dip_mv);
    w.put("peak_noise_mv", this->peak_noise_mv);
    w.put("power_status", this->power_status);
    w.put("power_fault", this->power_fault);

    w.put("bus_status", this->bus_status);
    w.put("cable_disconnected", this->cable_disconnected);
    w.put("polarity_reversed", this->polarity_reversed);
    w.put("hvac_online", this->hvac_online);
    w.put("latency_ms", this->latency_ms);
    w.put("framing_errors", this->framing_errors);
    w.put("parity_errors", this->parity_errors);
    w.put("recipe", this->recipe);
    w.put("recipe_src", this->recipe_src);
    w.put("recipe_ovr", this->recipe_ovr);
    w.put("uart_cfg", this->uart_cfg);
    w.put("baud", this->baud);
    w.put("official_build", this->official_build);

    if (this->free_heap_kb > 0.0f) {
      w.put("free_heap_kb", this->free_heap_kb);
      w.put("min_heap_kb", this->min_heap_kb);
      w.put("free_block_kb", this->free_block_kb);
      w.put("heap_frag_pct", this->heap_frag_pct);
    }
    if (std::isfinite(this->internal_temp_c)) {
      w.put("internal_temp_c", this->internal_temp_c);
    }
    w.put("wifi_rssi", this->wifi_rssi);
    w.put("uptime_s", this->uptime_s);
  }
};

// 3. Dual-OTA Partition & Boot Probation Lifecycle Slice (~160B)
// Polled strictly on-demand during OTA flashing, 30s probation countdown, and rollback evaluation.
struct OtaTelemetrySlice {
  const char *flash_status{"verified"};
  const char *running_slot{"ota_0"};
  const char *firmware_version{"unknown"};
  char commit[16]{"unknown"};
  uint16_t trial_remaining_s{0};
  const char *fail_reason{"none"};
  const char *failed_slot{""};
  const char *failed_ver{""};
  uint32_t rollback_count{0};
  bool rollback_pending{false};
  uint32_t uptime_s{0};
  bool official_build{false};

  static OtaTelemetrySlice capture(const OpenHVACCore &core);
  static OtaTelemetrySlice capture(const OpenHVACCore &core, const SystemVerdict &v);

  template <typename W>
  void serialize(W &w) const {
    w.put("flash_status", this->flash_status);
    w.put("running_slot", this->running_slot);
    w.put("firmware_version", this->firmware_version);
    w.put("commit", this->commit);
    if (this->trial_remaining_s > 0) {
      w.put("trial_remaining_s", this->trial_remaining_s);
    }
    w.put("fail_reason", this->fail_reason);
    if (this->failed_slot && this->failed_slot[0] != '\0') {
      w.put("failed_slot", this->failed_slot);
    }
    if (this->failed_ver && this->failed_ver[0] != '\0') {
      w.put("failed_ver", this->failed_ver);
    }
    if (this->rollback_count > 0) {
      w.put("rollback_cnt", this->rollback_count);
    }
    w.put("official_build", this->official_build);
    w.put("rollback_pending", this->rollback_pending);
    w.put("uptime_s", this->uptime_s);
  }
};

// 4. Granular Power Diagnostic Slice (~140B)
struct PowerTelemetrySlice {
  const char *power_status{"nominal"};
  float supply_voltage{3.3f};
  int32_t voltage_dip_mv{0};
  uint16_t peak_noise_mv{0};
  bool power_fault{false};
  uint16_t v_cold_mv{3300};
  uint16_t v_post_rf_mv{0};
  float adc_divider{2.0f};

  static PowerTelemetrySlice capture(const OpenHVACCore &core);
  static PowerTelemetrySlice capture(const OpenHVACCore &core, const SystemVerdict &v);

  template <typename W>
  void serialize(W &w) const {
    w.put("power_status", this->power_status);
    w.put("supply_voltage", this->supply_voltage);
    w.put("voltage_dip_mv", this->voltage_dip_mv);
    w.put("peak_noise_mv", this->peak_noise_mv);
    w.put("power_fault", this->power_fault);
    w.put("v_cold_mv", this->v_cold_mv);
    if (this->v_post_rf_mv > 0) {
      w.put("v_post_rf_mv", this->v_post_rf_mv);
    }
    w.put("adc_divider", this->adc_divider);
  }
};

// 5. Granular Physical HVAC Bus Diagnostic Slice (~160B)
struct BusTelemetrySlice {
  const char *bus_status{"synced"};
  const char *recipe{""};          // Active recipe id, "" on the compiled base
  const char *recipe_src{"compiled"};
  uint8_t recipe_ovr{0};
  uint8_t uart_cfg{0};
  uint32_t baud{9600};
  bool cable_disconnected{false};
  bool polarity_reversed{false};
  bool hvac_online{false};
  uint16_t latency_ms{0};
  uint32_t framing_errors{0};
  uint32_t parity_errors{0};
  uint32_t fifo_overflows{0};
  uint32_t break_detects{0};

  static BusTelemetrySlice capture(const OpenHVACCore &core);
  static BusTelemetrySlice capture(const OpenHVACCore &core, const SystemVerdict &v);

  template <typename W>
  void serialize(W &w) const {
    w.put("bus_status", this->bus_status);
    w.put("recipe", this->recipe);
    w.put("recipe_src", this->recipe_src);
    w.put("recipe_ovr", this->recipe_ovr);
    w.put("uart_cfg", this->uart_cfg);
    w.put("baud", this->baud);
    w.put("cable_disconnected", this->cable_disconnected);
    w.put("polarity_reversed", this->polarity_reversed);
    w.put("hvac_online", this->hvac_online);
    w.put("latency_ms", this->latency_ms);
    w.put("framing_errors", this->framing_errors);
    w.put("parity_errors", this->parity_errors);
    w.put("fifo_overflows", this->fifo_overflows);
    w.put("break_detects", this->break_detects);
  }
};

// 6. Granular System Lifecycle & Headroom Slice (~180B)
struct SystemTelemetrySlice {
  uint32_t boot_count{0};
  uint32_t brownouts{0};
  uint32_t unstable_boots{0};
  const char *reset_reason{"Unknown"};
  bool profile_mismatch{false};  // True for an unknown (future) board revision; not a hardware fault
  float free_heap_kb{0.0f};
  float min_heap_kb{0.0f};
  float free_block_kb{0.0f};
  uint8_t heap_frag_pct{0};
  float internal_temp_c{NAN};
  int8_t wifi_rssi{-127};
  uint32_t uptime_s{0};

  static SystemTelemetrySlice capture(const OpenHVACCore &core);

  template <typename W>
  void serialize(W &w) const {
    w.put("boot_count", this->boot_count);
    w.put("brownouts", this->brownouts);
    w.put("unstable_boots", this->unstable_boots);
    w.put("reset_reason", this->reset_reason);
    w.put("profile_mismatch", this->profile_mismatch);
    if (this->free_heap_kb > 0.0f) {
      w.put("free_heap_kb", this->free_heap_kb);
      w.put("min_heap_kb", this->min_heap_kb);
      w.put("free_block_kb", this->free_block_kb);
      w.put("heap_frag_pct", this->heap_frag_pct);
    }
    if (std::isfinite(this->internal_temp_c)) {
      w.put("internal_temp_c", this->internal_temp_c);
    }
    w.put("wifi_rssi", this->wifi_rssi);
    w.put("uptime_s", this->uptime_s);
  }
};

// Clean Backward-Compatibility Type Alias
using BuildTelemetrySlice = OtaTelemetrySlice;
using IdentityTelemetrySlice = StaticTelemetrySlice;

class TelemetryDispatcher {
 public:
  /**
   * DO NOT REMOVE / ARCHITECTURAL INVARIANT:
   * -------------------------------------------------------------------------
   * Granular Request/Response Telemetry Dispatcher (api.respond).
   *
   * THE IDEA:
   * - Strict Bounded Slices: Each subpath fits completely within a 512B stack
   *   buffer (BoundedJsonWriter<512>), guaranteeing zero heap allocation and
   *   eliminating multi-frame TCP fragmentation.
   * - Strict Subpath Segregation:
   *     "static" -> Device Identity & Hardware Baseline (queried once on connect).
   *     "live"   -> Real-Time Power, Bus, and System health (polled periodically).
   *     "ota"    -> Dual-OTA Partition & Probation status (polled during updates).
   *     "power"  -> Granular Power Rail Diagnostics (on-demand).
   *     "bus"    -> Granular HVAC Bus Diagnostics (on-demand).
   *     "system" -> Granular System & Memory Diagnostics (on-demand).
   * - Zero Monolithic Bloat: The anti-pattern "all" composite is eliminated.
   */
  template <typename T>
  static void populate_response(T &root, const OpenHVACCore &core, const std::string &subpath) {
    if (subpath == "static") {
      auto w = make_bounded_writer<640>(root, "static");
      StaticTelemetrySlice::capture(core).serialize(w);
      return;
    }

    if (subpath == "live") {
      // 640B = ESPHome SerializationBuffer stack limit; the recipe keys pushed live past 512B.
      auto w = make_bounded_writer<640>(root, "live");
      LiveTelemetrySlice::capture(core).serialize(w);
      return;
    }

    if (subpath == "ota") {
      auto w = make_bounded_writer<512>(root, "ota");
      OtaTelemetrySlice::capture(core).serialize(w);
      return;
    }

    if (subpath == "power") {
      auto w = make_bounded_writer<512>(root, "power");
      PowerTelemetrySlice::capture(core).serialize(w);
      return;
    }

    if (subpath == "bus") {
      auto w = make_bounded_writer<512>(root, "bus");
      BusTelemetrySlice::capture(core).serialize(w);
      return;
    }

    if (subpath == "system") {
      auto w = make_bounded_writer<512>(root, "system");
      SystemTelemetrySlice::capture(core).serialize(w);
      return;
    }

    // Unrecognized subpath: log warning and emit explicit error
    ESP_LOGW("openhvac.telemetry", "Unknown telemetry subpath '%s'", subpath.c_str());
    root["error"] = "unknown_subpath";
    root["requested"] = subpath.c_str();
  }
};

}  // namespace openhvac_core
}  // namespace esphome
