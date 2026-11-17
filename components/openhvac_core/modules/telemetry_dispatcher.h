#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include "system_evaluator.h"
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
    if (route.empty() || route == "build" || route == "flash") {
      SystemVerdict v = SystemVerdict::evaluate(core);
      root["flash_status"] = v.flash_status;
      root["fail_reason"] = v.fail_reason;
      root["firmware_version"] = v.app_version;
      root["commit"] = v.commit;
      root["running_slot"] = v.running_slot;
      root["uptime_s"] = millis() / 1000;
      if (route == "build" || route == "flash") {
        return;
      }
    }

    if (route == "bus") {
      SystemVerdict v = SystemVerdict::evaluate(core);
      root["bus_status"] = v.bus_status;
      root["cable_disconnected"] = core.bus().is_bus_silent();
      root["polarity_reversed"] = core.bus().is_polarity_inverted(core.lifecycle().get_boot_time());
      root["framing_errors"] = core.bus().get_framing_errors();
      root["parity_errors"] = core.bus().get_parity_errors();
      return;
    }

    if (route == "power") {
      SystemVerdict v = SystemVerdict::evaluate(core);
      root["power_status"] = v.power_status;
      root["supply_voltage"] = core.power().get_last_voltage();
      root["power_fault"] = core.power().is_fault();
      root["v_cold_mv"] = core.power().get_cold_voltage_mv();
      root["voltage_dip_mv"] = core.power().get_max_dip_mv();
      root["adc_divider"] = core.power().get_divider();
      return;
    }

    if (route == "identity") {
      SystemVerdict v = SystemVerdict::evaluate(core);
      root["identity_status"] = v.identity_status;
      root["board_name"] = core.identity().board_name.c_str();
      root["board_rev"] = core.identity().get_board_rev().c_str();
      root["hw_sku"] = core.identity().get_hw_sku();
      root["auth_sig"] = core.identity().auth_sig.c_str();
      root["is_signed"] = core.identity().is_hardware_signed();
      root["mfg_batch"] = core.identity().mfg_batch.c_str();
      root["identity_source"] = core.identity().source.c_str();
      return;
    }

    if (route == "system" || route == "lifecycle") {
      root["boot_count"] = SystemLifecycle::get_boot_count();
      root["brownouts"] = SystemLifecycle::get_brownout_count();
      root["unstable_boots"] = SystemLifecycle::get_unstable_reboot_count();
      root["reset_reason"] = core.lifecycle().get_reset_reason();
      root["profile_mismatch"] = core.identity().is_profile_mismatch();
#ifdef USE_ESP32
      root["free_heap_kb"] = esp_get_free_heap_size() / 1024.0f;
      root["min_heap_kb"] = esp_get_minimum_free_heap_size() / 1024.0f;
#endif
      root["uptime_s"] = millis() / 1000;
      return;
    }

    // Default "all" / composite response
    populate_all(root, core);
  }

 private:
  template <typename T>
  static void populate_all(T &root, const OpenHVACCore &core) {
    SystemVerdict v = SystemVerdict::evaluate(core);
    root["flash_status"] = v.flash_status;
    root["fail_reason"] = v.fail_reason;
    root["bus_status"] = v.bus_status;
    root["power_status"] = v.power_status;
    root["identity_status"] = v.identity_status;

    // Silicon Identity
    root["auth_sig"] = core.identity().auth_sig.c_str();
    root["is_signed"] = core.identity().is_hardware_signed();
    root["identity_source"] = core.identity().source.c_str();
    root["mfg_batch"] = core.identity().mfg_batch.c_str();
    root["board_name"] = core.identity().board_name.c_str();
    root["board_rev"] = core.identity().get_board_rev().c_str();
    root["hw_sku"] = core.identity().get_hw_sku();

    // Firmware Build
    root["firmware_version"] = v.app_version;
    root["commit"] = v.commit;
    root["running_slot"] = v.running_slot;

    // HVAC Bus
    root["cable_disconnected"] = core.bus().is_bus_silent();
    root["polarity_reversed"] = core.bus().is_polarity_inverted(core.lifecycle().get_boot_time());
    root["framing_errors"] = core.bus().get_framing_errors();
    root["parity_errors"] = core.bus().get_parity_errors();

    // Power & Health
    root["supply_voltage"] = core.power().get_last_voltage();
    root["power_fault"] = core.power().is_fault();
    root["v_cold_mv"] = core.power().get_cold_voltage_mv();
    root["voltage_dip_mv"] = core.power().get_max_dip_mv();
    root["adc_divider"] = core.power().get_divider();

    // Lifecycle & System
    root["boot_count"] = SystemLifecycle::get_boot_count();
    root["brownouts"] = SystemLifecycle::get_brownout_count();
    root["unstable_boots"] = SystemLifecycle::get_unstable_reboot_count();
    root["reset_reason"] = core.lifecycle().get_reset_reason();
    root["profile_mismatch"] = core.identity().is_profile_mismatch();
#ifdef USE_ESP32
    root["free_heap_kb"] = esp_get_free_heap_size() / 1024.0f;
    root["min_heap_kb"] = esp_get_minimum_free_heap_size() / 1024.0f;
#endif
    root["uptime_s"] = millis() / 1000;
  }
};

}  // namespace openhvac_core
}  // namespace esphome
