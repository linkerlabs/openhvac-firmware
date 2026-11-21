#pragma once

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <string>
#include <cmath>
#include "../utils/system_info.h"
#include "../lifecycle/system_evaluator.h"
#include "../utils/bounded_json_writer.h"

namespace esphome {
namespace openhvac_core {

class OpenHVACCore;

// 1. Build & OTA Flash Status Slice (~120B)
struct BuildTelemetrySlice {
  const char *flash_status{"verified"};
  const char *fail_reason{"none"};
  const char *firmware_version{"unknown"};
  char commit[16]{"unknown"};
  const char *running_slot{"ota_0"};
  uint32_t uptime_s{0};
  const char *failed_slot{""};
  const char *failed_ver{""};
  uint32_t rollback_count{0};
  bool rollback_pending{false};
  uint16_t trial_remaining_s{0};

  static BuildTelemetrySlice capture(const OpenHVACCore &core);
  static BuildTelemetrySlice capture(const OpenHVACCore &core, const SystemVerdict &v);

  template <typename W>
  void serialize(W &w) const {
    w.put("flash_status", this->flash_status);
    // In composite "all" stream, omit fail_reason when "none" to conserve the 640B stack budget (HA defaults to "none")
    if ((!w.get_subpath() || strcmp(w.get_subpath(), "all") != 0) || (this->fail_reason && strcmp(this->fail_reason, "none") != 0)) {
      w.put("fail_reason", this->fail_reason);
    }
    w.put("firmware_version", this->firmware_version);
    w.put("commit", this->commit);
    w.put("running_slot", this->running_slot);
    // In composite "all" stream, omit duplicate uptime_s (provided by SystemTelemetrySlice)
    if (!w.get_subpath() || strcmp(w.get_subpath(), "all") != 0) {
      w.put("uptime_s", this->uptime_s);
    }
    if (this->trial_remaining_s > 0) {
      w.put("trial_remaining_s", this->trial_remaining_s);
    }
    if (this->failed_slot && this->failed_slot[0] != '\0') {
      w.put("failed_slot", this->failed_slot);
    }
    if (this->failed_ver && this->failed_ver[0] != '\0') {
      w.put("failed_ver", this->failed_ver);
    }
    if (this->rollback_count > 0) {
      w.put("rollback_cnt", this->rollback_count);
    }
  }
};

// 2. Physical HVAC Bus Slice (~120B)
struct BusTelemetrySlice {
  const char *bus_status{"synced"};
  bool cable_disconnected{false};
  bool polarity_reversed{false};
  uint32_t framing_errors{0};
  uint32_t parity_errors{0};

  static BusTelemetrySlice capture(const OpenHVACCore &core);
  static BusTelemetrySlice capture(const OpenHVACCore &core, const SystemVerdict &v);

  template <typename W>
  void serialize(W &w) const {
    w.put("bus_status", this->bus_status);
    w.put("cable_disconnected", this->cable_disconnected);
    w.put("polarity_reversed", this->polarity_reversed);
    w.put("framing_errors", this->framing_errors);
    w.put("parity_errors", this->parity_errors);
  }
};

// 3. Power & Health Slice (~150B)
struct PowerTelemetrySlice {
  const char *power_status{"nominal"};
  float supply_voltage{3.3f};
  bool power_fault{false};
  uint32_t v_cold_mv{3300};
  int32_t voltage_dip_mv{0};
  float adc_divider{2.0f};

  static PowerTelemetrySlice capture(const OpenHVACCore &core);
  static PowerTelemetrySlice capture(const OpenHVACCore &core, const SystemVerdict &v);

  template <typename W>
  void serialize(W &w) const {
    w.put("power_status", this->power_status);
    w.put("supply_voltage", this->supply_voltage);
    w.put("power_fault", this->power_fault);
    w.put("v_cold_mv", this->v_cold_mv);
    w.put("voltage_dip_mv", this->voltage_dip_mv);
    // In composite "all" stream, omit static hardware resistor divider (available in subpath="power")
    if (!w.get_subpath() || strcmp(w.get_subpath(), "all") != 0) {
      w.put("adc_divider", this->adc_divider);
    }
  }
};

// 4. Silicon Identity Slice (~200B)
struct IdentityTelemetrySlice {
  const char *identity_status{"genuine_calibrated"};
  const char *auth_sig{""};
  bool is_signed{false};
  const char *identity_source{""};
  const char *mfg_batch{""};
  const char *board_name{"openhvac"};
  const char *board_rev{"1.0"};
  const char *hw_sku{""};

  static IdentityTelemetrySlice capture(const OpenHVACCore &core);
  static IdentityTelemetrySlice capture(const OpenHVACCore &core, const SystemVerdict &v);

  template <typename W>
  void serialize(W &w) const {
    w.put("identity_status", this->identity_status);
    w.put("is_signed", this->is_signed);
    w.put("board_rev", this->board_rev);
    w.put("hw_sku", this->hw_sku);

    // In composite "all" periodic stream, omit full 64-byte signature and static manufacturing
    // constants to conserve the 640B FreeRTOS stack budget; full metadata is provided when subpath is "identity".
    if (!w.get_subpath() || strcmp(w.get_subpath(), "all") != 0) {
      if (this->auth_sig && this->auth_sig[0] != '\0') {
        w.put("auth_sig", this->auth_sig);
      }
      w.put("identity_source", this->identity_source);
      w.put("mfg_batch", this->mfg_batch);
      w.put("board_name", this->board_name);
    }
  }
};

// 5. System Lifecycle & Headroom Slice (~200B)
struct SystemTelemetrySlice {
  uint32_t boot_count{0};
  uint32_t brownouts{0};
  uint32_t unstable_boots{0};
  const char *reset_reason{"Unknown"};
  bool profile_mismatch{false};
  float free_heap_kb{0.0f};
  float min_heap_kb{0.0f};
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
    // In composite "all" stream, omit profile_mismatch (covered canonically by identity_status)
    if (!w.get_subpath() || strcmp(w.get_subpath(), "all") != 0) {
      w.put("profile_mismatch", this->profile_mismatch);
    }
#ifdef USE_ESP32
    w.put("free_heap_kb", this->free_heap_kb);
    w.put("min_heap_kb", this->min_heap_kb);
#endif
    if (std::isfinite(this->internal_temp_c)) {
      w.put("internal_temp_c", this->internal_temp_c);
    }
    w.put("wifi_rssi", this->wifi_rssi);
    w.put("uptime_s", this->uptime_s);
  }
};

class TelemetryDispatcher {
 public:
  /**
   * DO NOT REMOVE / ARCHITECTURAL INVARIANT:
   * -------------------------------------------------------------------------
   * Granular Request/Response Telemetry Dispatcher (api.respond).
   *
   * THE IDEA:
   * - Edge-evaluated verdicts: The ESP32 evaluates its own health (flash, bus,
   *   power, identity) locally, emitting resolved verdicts to Home Assistant.
   * - Granular subpaths: Slices telemetry by intent ("build", "bus", "power",
   *   "identity", "system", or "all") rather than forcing monolithic dumps.
   * - Zero HA event bus load: Replies directly through Native API TCP socket.
   *
   * CRITICAL EMBEDDED CONSTRAINTS & PITFALLS:
   * 1. 640B Stack Buffer: ESPHome's JsonBuilder uses SerializationBuffer<640>.
   *    Subpaths <= 250B fit 100% on the FreeRTOS stack with ZERO dynamic heap
   *    allocations. If bloated beyond 640B, JsonBuilder falls back to heap realloc.
   * 2. Single TCP MTU Frame (< 1460B): Keeping slices small ensures immediate
   *    transmission without splitting across multiple TCP segments or overflowing
   *    lwIP socket buffers into heap-backed APIOverflowBuffer.
   * 3. Expansion Rule: When adding metrics, keep individual slices <= 250B or
   *    create a new dedicated subpath rather than bloating existing responses.
   * 4. Zero Copy: Assign string literals by pointer (const char*); avoid std::string.
   */
  template <typename T>
  static void populate_response(T &root, const OpenHVACCore &core, const std::string &subpath) {
    std::string route = subpath;
    if (route == "build" || route == "flash") {
      auto w = make_bounded_writer<512>(root, "build");
      BuildTelemetrySlice::capture(core).serialize(w);
      return;
    }

    if (route == "bus") {
      auto w = make_bounded_writer<512>(root, "bus");
      BusTelemetrySlice::capture(core).serialize(w);
      return;
    }

    if (route == "power") {
      auto w = make_bounded_writer<512>(root, "power");
      PowerTelemetrySlice::capture(core).serialize(w);
      return;
    }

    if (route == "identity") {
      auto w = make_bounded_writer<512>(root, "identity");
      IdentityTelemetrySlice::capture(core).serialize(w);
      return;
    }

    if (route == "system" || route == "lifecycle") {
      auto w = make_bounded_writer<512>(root, "system");
      SystemTelemetrySlice::capture(core).serialize(w);
      return;
    }

    // Explicit "all" or empty string (default)
    if (route.empty() || route == "all") {
      populate_all(root, core);
      return;
    }

    // Unrecognized subpath: log warning & return lightweight error
    ESP_LOGW("openhvac.telemetry", "Unknown telemetry subpath '%s'", route.c_str());
    root["error"] = "unknown_subpath";
    root["requested"] = route.c_str();
  }

 private:
  template <typename T>
  static void populate_all(T &root, const OpenHVACCore &core) {
    // 640B stack guard: bounds maximum composite payload to strictly fit within FreeRTOS stack buffer (zero malloc)
    SystemVerdict v = SystemVerdict::evaluate(core);
    auto w = make_bounded_writer<640>(root, "all");
    BuildTelemetrySlice::capture(core, v).serialize(w);
    BusTelemetrySlice::capture(core, v).serialize(w);
    PowerTelemetrySlice::capture(core, v).serialize(w);
    IdentityTelemetrySlice::capture(core, v).serialize(w);
    SystemTelemetrySlice::capture(core).serialize(w);
  }
};

}  // namespace openhvac_core
}  // namespace esphome
