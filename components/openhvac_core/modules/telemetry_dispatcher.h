#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include "system_evaluator.h"
#include "bounded_json_writer.h"
#include "../openhvac_core.h"

namespace esphome {
namespace openhvac_core {

class OpenHVACCore;

class TelemetryDispatcher {
 public:
  /**
   * Serializes the requested subpath into a compact JSON string.
   * Zero heap allocations: formats directly into caller-supplied buffer with bounds checking.
   *
   * @param core Reference to the OpenHVACCore coordinator.
   * @param subpath Subpath route ("build", "flash", "bus", "power", "system", "identity", or "all").
   * @param buffer Destination buffer.
   * @param max_len Maximum length of destination buffer.
   * @return Characters written (excluding null terminator), or 0 on error.
   */
  static size_t dispatch_json(const OpenHVACCore &core, const std::string &subpath, char *buffer, size_t max_len);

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
      SystemVerdict v = SystemVerdict::evaluate(core);
      w.put("flash_status", v.flash_status);
      w.put("fail_reason", v.fail_reason);
      w.put("firmware_version", v.app_version);
      w.put("commit", v.commit);
      w.put("running_slot", v.running_slot);
      w.put("uptime_s", static_cast<uint32_t>(millis() / 1000));
      return;
    }

    if (route == "bus") {
      auto w = make_bounded_writer<512>(root, "bus");
      SystemVerdict v = SystemVerdict::evaluate(core);
      w.put("bus_status", v.bus_status);
      w.put("cable_disconnected", core.bus().is_bus_silent());
      w.put("polarity_reversed", core.bus().is_polarity_inverted(core.lifecycle().get_boot_time()));
      w.put("framing_errors", core.bus().get_framing_errors());
      w.put("parity_errors", core.bus().get_parity_errors());
      return;
    }

    if (route == "power") {
      auto w = make_bounded_writer<512>(root, "power");
      SystemVerdict v = SystemVerdict::evaluate(core);
      w.put("power_status", v.power_status);
      w.put("supply_voltage", core.power().get_last_voltage());
      w.put("power_fault", core.power().is_fault());
      w.put("v_cold_mv", core.power().get_cold_voltage_mv());
      w.put("voltage_dip_mv", static_cast<int32_t>(core.power().get_max_dip_mv()));
      w.put("adc_divider", core.power().get_divider());
      return;
    }

    if (route == "identity") {
      auto w = make_bounded_writer<512>(root, "identity");
      SystemVerdict v = SystemVerdict::evaluate(core);
      w.put("identity_status", v.identity_status);
      w.put("board_name", core.identity().board_name.c_str());
      w.put("board_rev", core.identity().get_board_rev().c_str());
      w.put("hw_sku", core.identity().get_hw_sku());
      w.put("auth_sig", core.identity().auth_sig.c_str());
      w.put("is_signed", core.identity().is_hardware_signed());
      w.put("mfg_batch", core.identity().mfg_batch.c_str());
      w.put("identity_source", core.identity().source.c_str());
      return;
    }

    if (route == "system" || route == "lifecycle") {
      auto w = make_bounded_writer<512>(root, "system");
      w.put("boot_count", SystemLifecycle::get_boot_count());
      w.put("brownouts", SystemLifecycle::get_brownout_count());
      w.put("unstable_boots", SystemLifecycle::get_unstable_reboot_count());
      w.put("reset_reason", core.lifecycle().get_reset_reason());
      w.put("profile_mismatch", core.identity().is_profile_mismatch());
#ifdef USE_ESP32
      w.put("free_heap_kb", esp_get_free_heap_size() / 1024.0f);
      w.put("min_heap_kb", esp_get_minimum_free_heap_size() / 1024.0f);
#endif
      w.put("uptime_s", static_cast<uint32_t>(millis() / 1000));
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
    // 1024B ceiling guard: bounds maximum composite payload to fit within 1 TCP MTU
    auto w = make_bounded_writer<1024>(root, "all");

    SystemVerdict v = SystemVerdict::evaluate(core);
    w.put("flash_status", v.flash_status);
    w.put("fail_reason", v.fail_reason);
    w.put("bus_status", v.bus_status);
    w.put("power_status", v.power_status);
    w.put("identity_status", v.identity_status);

    // Silicon Identity
    w.put("auth_sig", core.identity().auth_sig.c_str());
    w.put("is_signed", core.identity().is_hardware_signed());
    w.put("identity_source", core.identity().source.c_str());
    w.put("mfg_batch", core.identity().mfg_batch.c_str());
    w.put("board_name", core.identity().board_name.c_str());
    w.put("board_rev", core.identity().get_board_rev().c_str());
    w.put("hw_sku", core.identity().get_hw_sku());

    // Firmware Build
    w.put("firmware_version", v.app_version);
    w.put("commit", v.commit);
    w.put("running_slot", v.running_slot);

    // HVAC Bus
    w.put("cable_disconnected", core.bus().is_bus_silent());
    w.put("polarity_reversed", core.bus().is_polarity_inverted(core.lifecycle().get_boot_time()));
    w.put("framing_errors", core.bus().get_framing_errors());
    w.put("parity_errors", core.bus().get_parity_errors());

    // Power & Health
    w.put("supply_voltage", core.power().get_last_voltage());
    w.put("power_fault", core.power().is_fault());
    w.put("v_cold_mv", core.power().get_cold_voltage_mv());
    w.put("voltage_dip_mv", static_cast<int32_t>(core.power().get_max_dip_mv()));
    w.put("adc_divider", core.power().get_divider());

    // Lifecycle & System
    w.put("boot_count", SystemLifecycle::get_boot_count());
    w.put("brownouts", SystemLifecycle::get_brownout_count());
    w.put("unstable_boots", SystemLifecycle::get_unstable_reboot_count());
    w.put("reset_reason", core.lifecycle().get_reset_reason());
    w.put("profile_mismatch", core.identity().is_profile_mismatch());
#ifdef USE_ESP32
    w.put("free_heap_kb", esp_get_free_heap_size() / 1024.0f);
    w.put("min_heap_kb", esp_get_minimum_free_heap_size() / 1024.0f);
#endif
    w.put("uptime_s", static_cast<uint32_t>(millis() / 1000));
  }
};

}  // namespace openhvac_core
}  // namespace esphome
