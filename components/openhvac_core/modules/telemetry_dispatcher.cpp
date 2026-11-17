#include "telemetry_dispatcher.h"
#include "../openhvac_core.h"
#include "diagnostic_telemetry.h"
#include <cstdio>
#include <cstring>

#ifdef USE_ESP32
#include <esp_system.h>
#endif

namespace esphome {
namespace openhvac_core {

size_t TelemetryDispatcher::dispatch_json(const OpenHVACCore &core, const std::string &subpath, char *buffer, size_t max_len) {
  if (buffer == nullptr || max_len == 0) {
    return 0;
  }

  int written = 0;

  if (subpath == "build" || subpath == "flash") {
    SystemVerdict v = SystemVerdict::evaluate(core);
    written = snprintf(
        buffer, max_len,
        "{\"flash_status\":\"%s\","
        "\"fail_reason\":\"%s\","
        "\"firmware_version\":\"%s\","
        "\"commit\":\"%s\","
        "\"running_slot\":\"%s\","
        "\"uptime_s\":%u}",
        v.flash_status,
        v.fail_reason,
        v.app_version,
        v.commit,
        v.running_slot ? v.running_slot : "unknown",
        static_cast<unsigned int>(millis() / 1000));
  } else if (subpath == "bus") {
    SystemVerdict v = SystemVerdict::evaluate(core);
    written = snprintf(
        buffer, max_len,
        "{\"bus_status\":\"%s\","
        "\"cable_disconnected\":%s,"
        "\"polarity_reversed\":%s,"
        "\"framing_errors\":%u,"
        "\"parity_errors\":%u}",
        v.bus_status,
        core.bus().is_bus_silent() ? "true" : "false",
        core.bus().is_polarity_inverted(core.lifecycle().get_boot_time()) ? "true" : "false",
        static_cast<unsigned int>(core.bus().get_framing_errors()),
        static_cast<unsigned int>(core.bus().get_parity_errors()));
  } else if (subpath == "power") {
    SystemVerdict v = SystemVerdict::evaluate(core);
    written = snprintf(
        buffer, max_len,
        "{\"power_status\":\"%s\","
        "\"supply_voltage\":%.2f,"
        "\"power_fault\":%s,"
        "\"v_cold_mv\":%u,"
        "\"voltage_dip_mv\":%d,"
        "\"adc_divider\":%.3f}",
        v.power_status,
        core.power().get_last_voltage(),
        core.power().is_fault() ? "true" : "false",
        static_cast<unsigned int>(core.power().get_cold_voltage_mv()),
        static_cast<int>(core.power().get_max_dip_mv()),
        core.power().get_divider());
  } else if (subpath == "identity") {
    SystemVerdict v = SystemVerdict::evaluate(core);
    written = snprintf(
        buffer, max_len,
        "{\"identity_status\":\"%s\","
        "\"board_name\":\"%s\","
        "\"board_rev\":\"%s\","
        "\"hw_sku\":\"%s\","
        "\"auth_sig\":\"%s\","
        "\"is_signed\":%s,"
        "\"mfg_batch\":\"%s\","
        "\"identity_source\":\"%s\"}",
        v.identity_status,
        core.identity().board_name.c_str(),
        core.identity().get_board_rev().c_str(),
        core.identity().get_hw_sku(),
        core.identity().auth_sig.c_str(),
        core.identity().is_hardware_signed() ? "true" : "false",
        core.identity().mfg_batch.c_str(),
        core.identity().source.c_str());
  } else if (subpath == "system" || subpath == "lifecycle") {
    float free_heap = 0.0f;
    float min_heap = 0.0f;
#ifdef USE_ESP32
    free_heap = esp_get_free_heap_size() / 1024.0f;
    min_heap = esp_get_minimum_free_heap_size() / 1024.0f;
#endif
    written = snprintf(
        buffer, max_len,
        "{\"boot_count\":%u,"
        "\"brownouts\":%u,"
        "\"unstable_boots\":%u,"
        "\"reset_reason\":\"%s\","
        "\"profile_mismatch\":%s,"
        "\"free_heap_kb\":%.1f,"
        "\"min_heap_kb\":%.1f,"
        "\"uptime_s\":%u}",
        static_cast<unsigned int>(SystemLifecycle::get_boot_count()),
        static_cast<unsigned int>(SystemLifecycle::get_brownout_count()),
        static_cast<unsigned int>(SystemLifecycle::get_unstable_reboot_count()),
        core.lifecycle().get_reset_reason(),
        core.identity().is_profile_mismatch() ? "true" : "false",
        free_heap,
        min_heap,
        static_cast<unsigned int>(millis() / 1000));
  } else {
    // Default: full composite snapshot
    DiagnosticTelemetrySnapshot snap = DiagnosticTelemetrySnapshot::capture(core);
    return snap.to_json(buffer, max_len);
  }

  if (written < 0 || static_cast<size_t>(written) >= max_len) {
    buffer[max_len - 1] = '\0';
    return 0;
  }

  return static_cast<size_t>(written);
}

}  // namespace openhvac_core
}  // namespace esphome
