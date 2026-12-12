#pragma once

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <string>
#include <cmath>
#include "../../openhvac_config.h"
#include "../hvac/hvac_config.h"
#include "../utils/system_info.h"
#include "../platform_snapshot.h"
#include "../lifecycle/system_evaluator.h"
#include "../utils/bounded_json_writer.h"
#include "../utils/build_epoch.h"
#include "field_groups.h"

namespace esphome {
namespace openhvac_core {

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
  bool hw_flags_conflict{false};  // same, for the hardware flags
  const char *mfg_batch{""};
  float adc_divider{2.0f};
  uint16_t v_cold_mv{3300};
  uint16_t v_post_rf_mv{0};
  const char *reset_reason{"Unknown"};
  uint32_t boot_count{0};
  uint32_t build_time{0};

  static StaticTelemetrySlice capture(const PlatformSnapshot &snap, const SystemVerdict &v);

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
    write_capabilities({this->recipe_caps, this->contract_version}, w);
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
    if (this->hw_flags_conflict) {
      w.put("hw_flags_conflict", true);
    }
    w.put("mfg_batch", this->mfg_batch);
    w.put("adc_divider", this->adc_divider);
    w.put("v_cold_mv", this->v_cold_mv);
    if (this->v_post_rf_mv > 0) {
      w.put("v_post_rf_mv", this->v_post_rf_mv);
    }
    write_boot_facts({this->reset_reason, this->boot_count}, w);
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

  static LiveTelemetrySlice capture(const PlatformSnapshot &snap, const SystemVerdict &v);

  template <typename W>
  void serialize(W &w) const {
    w.put("supply_voltage", this->supply_voltage);
    w.put("voltage_dip_mv", this->voltage_dip_mv);
    w.put("peak_noise_mv", this->peak_noise_mv);
    w.put("power_status", this->power_status);
    w.put("power_fault", this->power_fault);

    write_bus_verdict(this->bus_status, this->hvac_online, w);
    w.put("cable_disconnected", this->cable_disconnected);
    w.put("polarity_reversed", this->polarity_reversed);
    w.put("latency_ms", this->latency_ms);
    w.put("framing_errors", this->framing_errors);
    w.put("parity_errors", this->parity_errors);
    write_recipe_state({this->recipe, this->recipe_src, this->recipe_ovr, this->uart_cfg, this->baud}, w);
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
  // OTA probation (WP-OTA-1). trial_active: the running image is on probation (updates and the revert button should be
  // disabled by the client). seal_reason: how the image was sealed, once it was. wifi_gate*: the Wi-Fi gate verdict and the
  // evidence behind it, present while (and after) the boot was an OTA trial.
  bool trial_active{false};
  const char *seal_reason{""};
  const char *wifi_gate{""};
  uint32_t wifi_aps{0};
  bool wifi_own_ssid_seen{false};
  uint32_t wifi_last_reason{0};

  static OtaTelemetrySlice capture(const PlatformSnapshot &snap, const SystemVerdict &v);

  template <typename W>
  void serialize(W &w) const {
    write_ota_state({this->flash_status, this->trial_active, this->trial_remaining_s, this->seal_reason, this->wifi_gate}, w);
    w.put("running_slot", this->running_slot);
    w.put("firmware_version", this->firmware_version);
    w.put("commit", this->commit);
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
    if (this->wifi_gate && this->wifi_gate[0] != '\0') {
      w.put("wifi_aps", this->wifi_aps);
      w.put("wifi_own_ssid", this->wifi_own_ssid_seen);
      w.put("wifi_last_reason", this->wifi_last_reason);
    }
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

  static PowerTelemetrySlice capture(const PlatformSnapshot &snap, const SystemVerdict &v);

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

  static BusTelemetrySlice capture(const PlatformSnapshot &snap, const SystemVerdict &v);

  template <typename W>
  void serialize(W &w) const {
    write_bus_verdict(this->bus_status, this->hvac_online, w);
    write_recipe_state({this->recipe, this->recipe_src, this->recipe_ovr, this->uart_cfg, this->baud}, w);
    w.put("cable_disconnected", this->cable_disconnected);
    w.put("polarity_reversed", this->polarity_reversed);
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
  bool verbose_debug{false};     // RAM only: false after every reboot
  float free_heap_kb{0.0f};
  float min_heap_kb{0.0f};
  float free_block_kb{0.0f};
  uint8_t heap_frag_pct{0};
  float internal_temp_c{NAN};
  int8_t wifi_rssi{-127};
  uint32_t uptime_s{0};
  // WP-SETUP-1: appended after the positional members above (capture() brace-initialises those)
  const char *setup_state{"virgin"};  // "virgin" | "configured"
  bool has_nvs{false};                // false: the NVS statistics could not be read, the four nvs_* keys are omitted
  NvsStatsView nvs{};                 // entries of 32 B in the default `nvs` partition

  static SystemTelemetrySlice capture(const PlatformSnapshot &snap);

  template <typename W>
  void serialize(W &w) const {
    w.put("boot_count", this->boot_count);
    w.put("brownouts", this->brownouts);
    w.put("unstable_boots", this->unstable_boots);
    w.put("reset_reason", this->reset_reason);
    w.put("profile_mismatch", this->profile_mismatch);
    w.put("verbose_debug", this->verbose_debug);
    write_setup_state(this->setup_state, w);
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
    if (this->has_nvs) {
      write_nvs_stats(this->nvs, w);
    }
  }
};

// 7. Firmware History & Other-Slot Slice (~370B worst case)
// What is installed in the other OTA slot, and what changed at this boot. On demand only.
struct HistoryTelemetrySlice {
  // The other OTA slot (written by the shared write_other_slot group, the same one device_boot uses)
  OtherSlotInfo other{};

  // The change detected at this boot
  const char *last_change{"none"};
  bool has_changed_from{false};  // false for none / first_install
  char changed_from_brand[FW_BRAND_LEN]{};
  char changed_from_version[FW_VERSION_LEN]{};
  char changed_from_commit[FW_COMMIT_LEN]{};
  char changed_from_sha[FW_SHA_LEN]{};
  bool recipe_cleared{false};  // this boot's image commit erased a saved recipe of another brand

  static HistoryTelemetrySlice capture(const PlatformSnapshot &snap);

  template <typename W>
  void serialize(W &w) const {
    write_other_slot(this->other, w);
    w.put("last_change", this->last_change);
    if (this->has_changed_from) {
      w.put("changed_from_brand", this->changed_from_brand);
      w.put("changed_from_version", this->changed_from_version);
      w.put("changed_from_commit", this->changed_from_commit);
      w.put("changed_from_sha", this->changed_from_sha);
    }
    w.put("recipe_cleared", this->recipe_cleared);
  }
};

// 8. Device Identity & Authenticity Slice (about 394B with a factory block, about 190B without)
// The signed factory block for Home Assistant to verify (WP-ID-1c). The device does no crypto and never verifies it:
// `identity_status` `signed` only means a signature field is present. `mac` is exactly what the jig signs.
struct IdentityTelemetrySlice {
  const char *board_name{identity::CANONICAL_PROJECT_NAME};
  const char *board_rev{""};
  const char *hw_sku_name{"unknown"};
  const char *identity_status{"unsigned"};      // "signed" (present, NOT verified), "unsigned", "unknown_revision"
  const char *identity_source_name{"Unknown"};
  uint8_t id_source{0};                          // 1 = eFuse, 2 = factory_data, 3 = unprovisioned
  uint8_t key_id{0};
  char mac[18]{};                                // "AA:BB:CC:DD:EE:FF"
  const char *id_block{""};                      // 192 lowercase hex chars, "" without a factory block

  static IdentityTelemetrySlice capture(const PlatformSnapshot &snap, const SystemVerdict &v);

  template <typename W>
  void serialize(W &w) const {
    write_identity_names({this->board_name, this->board_rev, this->hw_sku_name, this->identity_status,
                          this->identity_source_name}, w);
    w.put("mac", this->mac);
    write_authenticity({this->id_source, this->key_id, this->id_block}, w);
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
   *     "history" -> Other-slot image and last firmware change (on-demand).
   *     "identity" -> Identity strings and the signed factory block for HA to verify (on connect).
   * - Zero Monolithic Bloat: The anti-pattern "all" composite is eliminated.
   */
  template <typename T>
  static void populate_response(T &root, const PlatformSnapshot &snap, const std::string &subpath) {
    const SystemVerdict verdict = SystemVerdict::evaluate(snap);
    if (subpath == "static") {
      auto w = make_bounded_writer<640>(root, "static");
      StaticTelemetrySlice::capture(snap, verdict).serialize(w);
      return;
    }

    if (subpath == "live") {
      // 640B = ESPHome SerializationBuffer stack limit; the recipe keys pushed live past 512B.
      auto w = make_bounded_writer<640>(root, "live");
      LiveTelemetrySlice::capture(snap, verdict).serialize(w);
      return;
    }

    if (subpath == "ota") {
      auto w = make_bounded_writer<512>(root, "ota");
      OtaTelemetrySlice::capture(snap, verdict).serialize(w);
      return;
    }

    if (subpath == "power") {
      auto w = make_bounded_writer<512>(root, "power");
      PowerTelemetrySlice::capture(snap, verdict).serialize(w);
      return;
    }

    if (subpath == "bus") {
      auto w = make_bounded_writer<512>(root, "bus");
      BusTelemetrySlice::capture(snap, verdict).serialize(w);
      return;
    }

    if (subpath == "system") {
      auto w = make_bounded_writer<512>(root, "system");
      SystemTelemetrySlice::capture(snap).serialize(w);
      return;
    }

    if (subpath == "history") {
      auto w = make_bounded_writer<512>(root, "history");
      HistoryTelemetrySlice::capture(snap).serialize(w);
      return;
    }

    if (subpath == "identity") {
      // 640B: the 96-byte factory block alone is 192 hex characters; the whole slice serialises to about 394 B.
      auto w = make_bounded_writer<640>(root, "identity");
      IdentityTelemetrySlice::capture(snap, verdict).serialize(w);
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
