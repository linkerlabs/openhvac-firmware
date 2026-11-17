#include "framework/test_framework.h"
#include "modules/openhvac_descriptor.h"
#include "modules/ota_slot_manager.h"
#include <cstring>
#include <string>

using namespace esphome::openhvac_core;

TEST_CASE(test_descriptor_layout_and_magic) {
  // 1. Strict memory layout invariants for binary rodata placement
  CHECK_EQ(sizeof(OpenHvacBinaryDescriptor), 80u);
  CHECK_EQ(static_cast<uint32_t>(OPENHVAC_DESC_MAGIC), 0x4F485643u);  // "OHVC"

  // Field offset invariants
  CHECK_EQ(offsetof(OpenHvacBinaryDescriptor, magic), 0u);
  CHECK_EQ(offsetof(OpenHvacBinaryDescriptor, struct_version), 4u);
  CHECK_EQ(offsetof(OpenHvacBinaryDescriptor, hw_family), 5u);
  CHECK_EQ(offsetof(OpenHvacBinaryDescriptor, flags), 6u);
  CHECK_EQ(offsetof(OpenHvacBinaryDescriptor, brand), 8u);
  CHECK_EQ(offsetof(OpenHvacBinaryDescriptor, firmware_version), 24u);
  CHECK_EQ(offsetof(OpenHvacBinaryDescriptor, git_commit), 40u);
  CHECK_EQ(offsetof(OpenHvacBinaryDescriptor, build_date), 56u);
  CHECK_EQ(offsetof(OpenHvacBinaryDescriptor, build_time), 68u);

  // 2. Pure descriptor validation predicate
  OpenHvacBinaryDescriptor desc{};
  std::memset(&desc, 0, sizeof(desc));
  desc.magic = OPENHVAC_DESC_MAGIC;
  desc.struct_version = 1;
  desc.hw_family = 1;
  snprintf(desc.brand, sizeof(desc.brand), "mitsubishi");
  snprintf(desc.firmware_version, sizeof(desc.firmware_version), "1.0.0");
  snprintf(desc.git_commit, sizeof(desc.git_commit), "51676dc");

  CHECK(is_descriptor_valid(desc));

  // Corrupted magic rejection
  desc.magic = 0xDEADBEEF;
  CHECK_FALSE(is_descriptor_valid(desc));

  // Unsupported future schema rejection
  desc.magic = OPENHVAC_DESC_MAGIC;
  desc.struct_version = 2;
  CHECK_FALSE(is_descriptor_valid(desc));
}

TEST_CASE(test_cross_brand_compatibility_rules) {
  // 1. Exact brand matching
  CHECK(is_brand_compatible("mitsubishi", "mitsubishi"));
  CHECK(is_brand_compatible("daikin", "daikin"));
  CHECK(is_brand_compatible("hisense", "hisense"));

  // 2. Cross-brand mismatches (Must strictly reject to prevent protocol damage)
  CHECK_FALSE(is_brand_compatible("daikin", "mitsubishi"));
  CHECK_FALSE(is_brand_compatible("mitsubishi", "daikin"));
  CHECK_FALSE(is_brand_compatible("carrier", "hisense"));

  // 3. Null / empty edge cases
  CHECK_FALSE(is_brand_compatible(nullptr, "mitsubishi"));
  CHECK_FALSE(is_brand_compatible("", "mitsubishi"));

  // 4. Unbound running brand (allows flashing generic or newly provisioned units)
  CHECK(is_brand_compatible("mitsubishi", ""));
  CHECK(is_brand_compatible("mitsubishi", "unknown"));

  // 5. Backward-compatible prefix heuristic
  CHECK(is_brand_compatible("openhvac-mitsubishi", "mitsubishi"));
  CHECK(is_brand_compatible("openhvac-daikin", "daikin"));
  CHECK_FALSE(is_brand_compatible("openhvac-daikin", "mitsubishi"));
}

TEST_CASE(test_project_compatibility_rules) {
  // 1. Canonical OpenHVAC project name
  CHECK(is_project_compatible("openhvac"));

  // 2. Legacy LinkerLabs OpenHVAC project name
  CHECK(is_project_compatible("linkerlabs.openhvac"));

  // 3. Foreign / generic ESPHome projects must be rejected
  CHECK_FALSE(is_project_compatible("esphome"));
  CHECK_FALSE(is_project_compatible("esphome-web"));
  CHECK_FALSE(is_project_compatible("custom-thermostat"));
  CHECK_FALSE(is_project_compatible(""));
}

TEST_CASE(test_trial_rollback_threshold_logic) {
  // 1. Stable, non-trial boots: NEVER rollback regardless of reboot count
  CHECK_FALSE(should_trigger_trial_rollback(false, false, 0));
  CHECK_FALSE(should_trigger_trial_rollback(false, false, 1));
  CHECK_FALSE(should_trigger_trial_rollback(false, false, 2));
  CHECK_FALSE(should_trigger_trial_rollback(false, false, 10));

  // 2. Active RTC trial mode
  // Count 0: First boot into trial -> no rollback
  CHECK_FALSE(should_trigger_trial_rollback(true, false, 0));
  // Count 1: Single crash / transient brownout -> trial still allowed
  CHECK_FALSE(should_trigger_trial_rollback(true, false, 1));
  // Count 2: Second consecutive crash -> CRASH-LOOP TRIGGERED!
  CHECK(should_trigger_trial_rollback(true, false, 2));
  // Count >= 3: Severe crash-loop -> rollback triggered
  CHECK(should_trigger_trial_rollback(true, false, 3));
  CHECK(should_trigger_trial_rollback(true, false, 99));

  // 3. ESP-IDF pending verification state (otadata)
  CHECK_FALSE(should_trigger_trial_rollback(false, true, 0));
  CHECK_FALSE(should_trigger_trial_rollback(false, true, 1));
  CHECK(should_trigger_trial_rollback(false, true, 2));
  CHECK(should_trigger_trial_rollback(false, true, 5));
}

TEST_CASE(test_inactive_slot_status_resolution) {
  // 1. Valid candidate ready for swap
  SlotInspectionResult ready{};
  ready.is_safe_to_boot = true;
  ready.rejection_reason = "Ready for safe slot swap";
  CHECK_EQ(resolve_inactive_slot_status(ready), "Ready for Swap");

  // 2. Empty / unwritten slot
  SlotInspectionResult empty{};
  empty.is_empty = true;
  empty.rejection_reason = "Image validation failed: ESP_ERR_IMAGE_INVALID (empty/corrupted flash)";
  CHECK_EQ(resolve_inactive_slot_status(empty), "Empty / Unwritten");

  // 3. Condemned slot rejection
  SlotInspectionResult condemned{};
  condemned.is_condemned = true;
  condemned.rejection_reason = "Partition previously rejected/aborted by system";
  CHECK_EQ(resolve_inactive_slot_status(condemned), "Partition previously rejected/aborted by system");

  // 4. Brand mismatch rejection
  SlotInspectionResult mismatch{};
  mismatch.brand_compatible = false;
  mismatch.rejection_reason = "Brand mismatch: target slot does not match current brand (mitsubishi)";
  CHECK_EQ(resolve_inactive_slot_status(mismatch), "Brand mismatch: target slot does not match current brand (mitsubishi)");

  // 5. Default fallback
  SlotInspectionResult fallback{};
  CHECK_EQ(resolve_inactive_slot_status(fallback), "Invalid / Incompatible");
}
