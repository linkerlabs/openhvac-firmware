#include "framework/test_framework.h"
#include "modules/hardware/openhvac_descriptor.h"
#include "modules/lifecycle/ota_slot_manager.h"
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

  // Build origin flags
  CHECK_FALSE(is_official_build(desc));
  desc.flags = BUILD_FLAG_OFFICIAL;
  CHECK(is_official_build(desc));
  desc.flags = BUILD_FLAG_COMMUNITY;
  CHECK_FALSE(is_official_build(desc));

  // Corrupted magic rejection
  desc.magic = 0xDEADBEEF;
  CHECK_FALSE(is_descriptor_valid(desc));

  // Unsupported future schema rejection
  desc.magic = OPENHVAC_DESC_MAGIC;
  desc.struct_version = 2;
  CHECK_FALSE(is_descriptor_valid(desc));
}

TEST_CASE(test_descriptor_string_null_termination_safety) {
  OpenHvacBinaryDescriptor desc{};
  std::memset(&desc, 0, sizeof(desc));
  desc.magic = OPENHVAC_DESC_MAGIC;
  desc.struct_version = 1;
  snprintf(desc.brand, sizeof(desc.brand), "mitsubishi");
  snprintf(desc.firmware_version, sizeof(desc.firmware_version), "1.0.0");
  CHECK(is_descriptor_valid(desc));

  // Non-null-terminated brand string (all 16 bytes populated)
  std::memset(desc.brand, 'A', sizeof(desc.brand));
  CHECK_FALSE(is_descriptor_valid(desc));
  snprintf(desc.brand, sizeof(desc.brand), "mitsubishi");

  // Non-null-terminated firmware version string
  std::memset(desc.firmware_version, '1', sizeof(desc.firmware_version));
  CHECK_FALSE(is_descriptor_valid(desc));
  snprintf(desc.firmware_version, sizeof(desc.firmware_version), "1.0.0");

  // Empty brand string rejection
  desc.brand[0] = '\0';
  CHECK_FALSE(is_descriptor_valid(desc));

  // Zeroed flash block rejection
  OpenHvacBinaryDescriptor zeroed{};
  CHECK_FALSE(is_descriptor_valid(zeroed));

  // Erased flash (0xFF) rejection
  OpenHvacBinaryDescriptor erased{};
  std::memset(&erased, 0xFF, sizeof(erased));
  CHECK_FALSE(is_descriptor_valid(erased));
}

TEST_CASE(test_read_descriptor_from_fixed_offset_bytes) {
  OpenHvacBinaryDescriptor valid_desc{};
  valid_desc.magic = OPENHVAC_DESC_MAGIC;
  valid_desc.struct_version = 1;
  valid_desc.hw_family = 1;
  snprintf(valid_desc.brand, sizeof(valid_desc.brand), "daikin");
  snprintf(valid_desc.firmware_version, sizeof(valid_desc.firmware_version), "1.2.0");

  // The inspector reads exactly 80 bytes at OPENHVAC_DESC_OFFSET_APP (0x120) and nothing else.
  CHECK_EQ(static_cast<size_t>(OPENHVAC_DESC_OFFSET_APP), static_cast<size_t>(0x120));

  // 1. A valid descriptor is accepted, from a deliberately misaligned source
  uint8_t raw[sizeof(OpenHvacBinaryDescriptor) + 1];
  std::memcpy(raw + 1, &valid_desc, sizeof(valid_desc));
  OpenHvacBinaryDescriptor out{};
  CHECK(read_descriptor_from_bytes(raw + 1, sizeof(valid_desc), out));
  CHECK_EQ(std::string(out.brand), "daikin");
  CHECK_EQ(std::string(out.firmware_version), "1.2.0");

  // 2. Bad magic, bad struct version, erased flash and zeroed flash: no descriptor at the fixed offset = not OpenHVAC
  OpenHvacBinaryDescriptor bad = valid_desc;
  bad.magic = 0x12345678;
  CHECK_FALSE(read_descriptor_from_bytes(&bad, sizeof(bad), out));
  bad = valid_desc;
  bad.struct_version = 2;
  CHECK_FALSE(read_descriptor_from_bytes(&bad, sizeof(bad), out));
  uint8_t erased[sizeof(OpenHvacBinaryDescriptor)];
  std::memset(erased, 0xFF, sizeof(erased));
  CHECK_FALSE(read_descriptor_from_bytes(erased, sizeof(erased), out));
  std::memset(erased, 0x00, sizeof(erased));
  CHECK_FALSE(read_descriptor_from_bytes(erased, sizeof(erased), out));

  // 3. A descriptor that is NOT at the fixed offset is not found (no scanning): 4 bytes of shift breaks it
  uint8_t shifted[sizeof(OpenHvacBinaryDescriptor) + 4] = {};
  std::memcpy(shifted + 4, &valid_desc, sizeof(valid_desc));
  CHECK_FALSE(read_descriptor_from_bytes(shifted, sizeof(valid_desc), out));

  // 4. Wrong length or null source
  CHECK_FALSE(read_descriptor_from_bytes(&valid_desc, sizeof(valid_desc) - 1, out));
  CHECK_FALSE(read_descriptor_from_bytes(nullptr, sizeof(valid_desc), out));
}

TEST_CASE(test_cross_brand_switch_is_accepted) {
  // Universal multi-brand dongle: a different-brand OpenHVAC image is inspected as safe and swap-ready.
  const char *pairs[][2] = {{"daikin", "mitsubishi"}, {"mitsubishi", "daikin"}, {"carrier", "hisense"}};
  for (const auto &pair : pairs) {
    OpenHvacBinaryDescriptor desc{};
    snprintf(desc.brand, sizeof(desc.brand), "%s", pair[0]);
    std::string found;
    CHECK(evaluate_descriptor_verdict(&desc, &found) == DescriptorVerdict::OK);
    CHECK_EQ(found, std::string(pair[0]));

    // What PartitionInspector produces for that verdict: safe, so rollback_boot_slot's is_swap_ready() passes
    SlotInspectionResult res{};
    res.found_brand = found;
    res.is_safe_to_boot = true;
    CHECK_EQ(resolve_inactive_slot_status(res), "Ready for Swap");
    CHECK_FALSE(decide_ota_guard(res, true).revert);
  }
  // Non-OpenHVAC images are still rejected
  CHECK(evaluate_descriptor_verdict(nullptr) == DescriptorVerdict::NO_DESCRIPTOR);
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

  // 4. Non-OpenHVAC image rejection reason is surfaced
  SlotInspectionResult no_desc{};
  no_desc.rejection_reason = "No OpenHVAC descriptor";
  CHECK_EQ(resolve_inactive_slot_status(no_desc), "No OpenHVAC descriptor");

  // 5. Default fallback
  SlotInspectionResult fallback{};
  CHECK_EQ(resolve_inactive_slot_status(fallback), "Invalid / Incompatible");
}
