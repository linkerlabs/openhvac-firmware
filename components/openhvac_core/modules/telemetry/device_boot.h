#pragma once

// The `device_boot` event payload (WP-ID-1b) and the per-boot `boot_id`.
//
// `device_boot` is sent on EVERY Home Assistant API connect, first, through the checked delivery path of EventDispatcher.
// It carries everything Home Assistant used to poll: what runs (brand, version, slot), what changed at this boot (`kind`),
// the other slot, the OTA probation state, the effective recipe and the bus verdict. Home Assistant dedupes the one-shot
// work (logbook entry, brand reconciliation) on (mac, boot_id) and only refreshes live state when it has seen the id.
//
// The payload is a sequence of shared field groups (field_groups.h), no logic. The identity groups (board names, id_source,
// key_id, id_block) are the same writers the `identity` telemetry subpath uses; the device never verifies the block.
// tests/test_ha_contract.py reads write_device_boot() and the groups it calls.

#include <cstdint>
#include <cstdio>
#include "field_groups.h"
#include "../hardware/openhvac_descriptor.h"
#include "../lifecycle/system_evaluator.h"
#include "../platform_snapshot.h"
#include "../utils/system_info.h"
#include "../../openhvac_config.h"
#include "../hvac/hvac_config.h"

namespace esphome {
namespace openhvac_core {

// 16 lowercase hex characters (64 random bits) + NUL.
static constexpr size_t BOOT_ID_LEN = 17;

// Pure formatting of the two random words (esp_random() on the device). snprintf into a known 17-byte buffer.
inline void format_boot_id(char *out, uint32_t hi, uint32_t lo) {
  snprintf(out, BOOT_ID_LEN, "%08x%08x", static_cast<unsigned int>(hi), static_cast<unsigned int>(lo));
}

// One id per boot: fixed by the first call (the first connect edge, when Wi-Fi is up and esp_random() is hardware random),
// identical for every later connect of the same boot, RAM only (a reset, panic or OTA reboot always makes a new one).
class BootId {
 public:
  void ensure(uint32_t hi, uint32_t lo) {
    if (this->id_[0] == '\0') {
      format_boot_id(this->id_, hi, lo);
    }
  }
  bool valid() const { return this->id_[0] != '\0'; }
  const char *c_str() const { return this->id_; }

 private:
  char id_[BOOT_ID_LEN]{};
};

// Writes every key of `device_boot` except the two common ones (mac, event), which the dispatcher puts first.
// `boot_id` must outlive the call (it is copied into the payload entry; 16 characters).
template <typename W>
inline void write_device_boot(const PlatformSnapshot &snap, const SystemVerdict &v, const char *boot_id, W &w) {
  w.put("boot_id", boot_id);
  write_capabilities({RECIPE_CAP_LAYERED, HA_CONTRACT_VERSION}, w);
  write_running_image({system_info::get_brand(), v.app_version, v.commit, v.running_slot,
                       is_official_build(G_OPENHVAC_DESCRIPTOR), system_info::get_build_epoch()}, w);
  write_firmware_change(snap.history.last_change, w);
  write_identity_names({snap.identity.board_name, snap.identity.board_rev, hw_sku_name(snap.identity), v.identity_status,
                        identity_source_name(snap.identity.source)}, w);
  write_authenticity({snap.identity.source, snap.identity.key_id, snap.identity.id_block}, w);
  write_recipe_state({snap.bus.recipe_id, snap.bus.recipe_src, snap.bus.recipe_ovr, snap.bus.uart_cfg, snap.bus.baud}, w);
  write_boot_facts({snap.lifecycle.reset_reason, snap.lifecycle.boot_count}, w);
  w.put("verbose_debug", snap.verbose_debug);
  write_setup_state(setup_state_name(snap.setup_state), w);
  write_bus_verdict(v.bus_status, snap.bus.hvac_online, w);
  write_other_slot(snap.history.other_slot, w);
  write_ota_state({v.flash_status, snap.lifecycle.ota_trial && !snap.lifecycle.boot_stable,
                   snap.lifecycle.trial_remaining_s, snap.lifecycle.seal_reason, snap.lifecycle.wifi_gate}, w);
}

}  // namespace openhvac_core
}  // namespace esphome
