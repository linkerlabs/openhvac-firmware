#pragma once

// Shared field writers: ONE function per group of facts, used by every wire format that carries the group, so a telemetry
// slice and an event can never drift apart (WP-ID-1, docs/indepth/identity_and_events_wp_id1.md section 5.3).
//
// A writer is a template on its sink `W`, a compile-time concept (no virtuals, no heap). `W` provides
//     void put(const char *key, const char *val);   // JSON backend aliases the pointer: `val` must outlive serialisation
//     void put(const char *key, <integer or bool> v);
//     void put_ref(const char *key, const char *val);  // long value (the WP-ID-1c id_block); caller keeps it alive
// Sinks: BoundedJsonWriter (telemetry, modules/utils/bounded_json_writer.h), KvPayload (events,
// modules/events/kv_payload.h) and the test-only KeyRecorder (tests/cpp/key_recorder.h).
//
// The contract drift test (tests/test_ha_contract.py) reads this file: every `w.put("key", ...)` is a key of the group,
// and a put inside an `if (...) {` block is conditional. Keep one put per line and write each condition as an `if` block.
//
// Each writer takes a small plain view (no pointers into other modules), so callers fill it from whatever snapshot they
// hold. Nothing here allocates; the longest value written is a 24-character version string.

#include <cstdint>
#include "../lifecycle/firmware_history.h"

namespace esphome {
namespace openhvac_core {

// -- recipe state: the effective UART recipe now (live, bus, device_boot, recipe_changed) -----------------------------
struct RecipeStateView {
  const char *recipe{""};  // "" on the compiled base
  const char *recipe_src{"compiled"};
  uint8_t recipe_ovr{0};  // HA layout: bit0 baud .. bit4 inv_tx
  uint8_t uart_cfg{0};    // effective: bit0 inv_rx, bit1 inv_tx, bit2-3 parity, bit4 2 stop bits
  uint32_t baud{9600};
};

template <typename W>
inline void write_recipe_state(const RecipeStateView &v, W &w) {
  w.put("recipe", v.recipe);
  w.put("recipe_src", v.recipe_src);
  w.put("recipe_ovr", v.recipe_ovr);
  w.put("uart_cfg", v.uart_cfg);
  w.put("baud", v.baud);
}

// -- capabilities (static, device_boot) ---------------------------------------------------------------------------------
struct CapabilitiesView {
  uint8_t recipe_caps{0};  // bit0 LAYERED, bit1 UART_FORMAT
  uint16_t contract_version{0};
};

template <typename W>
inline void write_capabilities(const CapabilitiesView &v, W &w) {
  w.put("recipe_caps", v.recipe_caps);
  w.put("contract_version", v.contract_version);
}

// -- boot facts (static, device_boot) -----------------------------------------------------------------------------------
struct BootFactsView {
  const char *reset_reason{"Unknown"};
  uint32_t boot_count{0};
};

template <typename W>
inline void write_boot_facts(const BootFactsView &v, W &w) {
  w.put("reset_reason", v.reset_reason);
  w.put("boot_count", v.boot_count);
}

// -- running image (device_boot) ----------------------------------------------------------------------------------------
struct RunningImageView {
  const char *brand{""};
  const char *firmware_version{""};
  const char *commit{""};
  const char *slot{"ota_0"};
  bool official_build{false};
  uint32_t build_time{0};  // unix seconds, 0 when unknown
};

template <typename W>
inline void write_running_image(const RunningImageView &v, W &w) {
  w.put("brand", v.brand);
  w.put("firmware_version", v.firmware_version);
  w.put("commit", v.commit);
  w.put("slot", v.slot);
  w.put("official_build", v.official_build);
  w.put("build_time", v.build_time);
}

// -- identity strings (device_boot, identity) -----------------------------------------------------------------------------
// `identity_status` `signed` only means a signature field is present: the device does no crypto and never verifies it.
struct IdentityNamesView {
  const char *board_name{""};
  const char *board_rev{""};
  const char *hw_sku_name{"unknown"};
  const char *identity_status{"unsigned"};       // signed | unsigned | unknown_revision
  const char *identity_source_name{"Unknown"};   // eFuse (locked) | Factory data | Unprovisioned | Unknown
};

template <typename W>
inline void write_identity_names(const IdentityNamesView &v, W &w) {
  w.put("board_name", v.board_name);
  w.put("board_rev", v.board_rev);
  w.put("hw_sku_name", v.hw_sku_name);
  w.put("identity_status", v.identity_status);
  w.put("identity_source_name", v.identity_source_name);
}

// -- authenticity stream (device_boot, identity): the signed block as the device holds it, for Home Assistant to verify --
struct AuthenticityView {
  uint8_t id_source{0};         // 1 eFuse, 2 factory_data, 3 unprovisioned
  uint8_t key_id{0};            // public key selector
  const char *id_block{""};     // 96 bytes as 192 lowercase hex chars, "" without a factory block (key omitted)
};

template <typename W>
inline void write_authenticity(const AuthenticityView &v, W &w) {
  w.put("id_source", v.id_source);
  w.put("key_id", v.key_id);
  if (v.id_block != nullptr && v.id_block[0] != '\0') {
    w.put_ref("id_block", v.id_block);
  }
}

// -- firmware change at this boot (device_boot): `kind` is always present ------------------------------------------------
template <typename W>
inline void write_firmware_change(const FirmwareChange &c, W &w) {
  w.put("kind", firmware_change_kind_str(c.kind));
  if (c.has_from) {
    w.put("from_brand", c.from.brand);
    w.put("from_version", c.from.version);
    w.put("from_commit", c.from.commit);
    w.put("from_sha", c.from.sha);
  }
}

// -- the other OTA slot (history slice, device_boot) ---------------------------------------------------------------------
template <typename W>
inline void write_other_slot(const OtherSlotInfo &o, W &w) {
  w.put("prev_slot", o.slot);
  w.put("prev_status", other_slot_status_str(o.status));
  if (o.has_image) {
    w.put("prev_brand", o.image.brand);
    w.put("prev_version", o.image.version);
    w.put("prev_commit", o.image.commit);
    w.put("prev_sha", o.image.sha);
    w.put("prev_built", o.image.build_time);
    w.put("prev_official", o.official);
  }
}

// -- OTA probation state (ota slice, device_boot) -------------------------------------------------------------------------
struct OtaStateView {
  const char *flash_status{"verified"};  // verified | verifying | rolled_back | degraded
  bool trial_active{false};
  uint16_t trial_remaining_s{0};
  const char *seal_reason{""};  // "" until the image was sealed
  const char *wifi_gate{""};    // "" unless this boot is an OTA trial
};

template <typename W>
inline void write_ota_state(const OtaStateView &v, W &w) {
  w.put("flash_status", v.flash_status);
  w.put("trial_active", v.trial_active);
  if (v.trial_remaining_s > 0) {
    w.put("trial_remaining_s", v.trial_remaining_s);
  }
  if (v.seal_reason != nullptr && v.seal_reason[0] != '\0') {
    w.put("seal_reason", v.seal_reason);
  }
  if (v.wifi_gate != nullptr && v.wifi_gate[0] != '\0') {
    w.put("wifi_gate", v.wifi_gate);
  }
}

// -- HVAC bus verdict (live, bus, device_boot) ----------------------------------------------------------------------------
template <typename W>
inline void write_bus_verdict(const char *bus_status, bool hvac_online, W &w) {
  w.put("bus_status", bus_status);
  w.put("hvac_online", hvac_online);
}

// -- setup state (system, device_boot; WP-SETUP-1) ---------------------------------------------------------------------------
template <typename W>
inline void write_setup_state(const char *setup_state, W &w) {
  w.put("setup_state", setup_state);  // "virgin" | "configured"
}

// -- NVS usage (system only, entries of 32 B; all four keys or none; WP-SETUP-1 D9) -----------------------------------------
struct NvsStatsView {
  uint32_t used{0};
  uint32_t free{0};
  uint32_t total{0};
  uint32_t namespaces{0};
};

template <typename W>
inline void write_nvs_stats(const NvsStatsView &v, W &w) {
  w.put("nvs_used", v.used);
  w.put("nvs_free", v.free);
  w.put("nvs_total", v.total);
  w.put("nvs_ns", v.namespaces);
}

}  // namespace openhvac_core
}  // namespace esphome
