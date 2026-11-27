#include "framework/test_framework.h"
#include "modules/events/event_dispatcher.h"
#include "modules/hardware/openhvac_descriptor.h"
#include "modules/lifecycle/ota_slot_manager.h"
#include "modules/lifecycle/partition_inspector.h"
#include <cstring>
#include <map>
#include <string>
#include <vector>

using namespace esphome::openhvac_core;

namespace {

OpenHvacBinaryDescriptor make_desc(const char *brand) {
  OpenHvacBinaryDescriptor d{};
  std::memset(&d, 0, sizeof(d));
  d.magic = OPENHVAC_DESC_MAGIC;
  d.struct_version = 1;
  d.hw_family = 1;
  std::memcpy(d.brand, brand, std::min(std::strlen(brand), sizeof(d.brand)));
  std::strcpy(d.firmware_version, "1.0.0");
  return d;
}

}  // namespace

TEST_CASE(test_ota_verdict_missing_descriptor_is_rejected) {
  std::string found = "stale";
  CHECK(evaluate_descriptor_verdict(nullptr, &found) == DescriptorVerdict::NO_DESCRIPTOR);
  CHECK_EQ(found, std::string(""));
  // An image without a descriptor is never accepted
  CHECK(evaluate_descriptor_verdict(nullptr) == DescriptorVerdict::NO_DESCRIPTOR);
  CHECK_EQ(std::string(descriptor_verdict_code(DescriptorVerdict::NO_DESCRIPTOR)), "no_descriptor");
}

TEST_CASE(test_ota_verdict_accepts_every_brand) {
  // Universal multi-brand dongle: any OpenHVAC image is accepted whatever brand the board ran before.
  const char *brands[] = {"mitsubishi", "hisense", "daikin", "carrier", "openhvac-daikin", "MITSUBISHI"};
  for (const char *b : brands) {
    OpenHvacBinaryDescriptor d = make_desc(b);
    std::string found;
    CHECK(evaluate_descriptor_verdict(&d, &found) == DescriptorVerdict::OK);
    CHECK_FALSE(found.empty());
  }
  OpenHvacBinaryDescriptor mitsu = make_desc("mitsubishi");
  std::string found;
  CHECK(evaluate_descriptor_verdict(&mitsu, &found) == DescriptorVerdict::OK);
  CHECK_EQ(found, std::string("mitsubishi"));
  CHECK_EQ(std::string(descriptor_verdict_code(DescriptorVerdict::OK)), "");
}

TEST_CASE(test_ota_verdict_brand_field_padding) {
  // Space padded field (NUL terminated after the padding)
  OpenHvacBinaryDescriptor spaced = make_desc("daikin   ");
  std::string found;
  CHECK(evaluate_descriptor_verdict(&spaced, &found) == DescriptorVerdict::OK);
  CHECK_EQ(found, std::string("daikin"));

  // Full 16 byte brand with no NUL terminator at all must not be over-read
  OpenHvacBinaryDescriptor full = make_desc("abcdefghijklmnop");
  CHECK_EQ(full.brand[15], 'p');
  std::string found_full;
  CHECK(evaluate_descriptor_verdict(&full, &found_full) == DescriptorVerdict::OK);
  CHECK_EQ(found_full, std::string("abcdefghijklmnop"));
}

TEST_CASE(test_ota_normalize_brand) {
  CHECK_EQ(normalize_brand("  OpenHVAC-Daikin ", 32), std::string("daikin"));
  CHECK_EQ(normalize_brand("abc\0def", 7), std::string("abc"));
  CHECK_EQ(normalize_brand("abcdef", 3), std::string("abc"));
  CHECK_EQ(normalize_brand(nullptr, 8), std::string(""));
}

TEST_CASE(test_ota_guard_decision) {
  SlotInspectionResult safe;
  safe.is_safe_to_boot = true;

  // A different-brand OpenHVAC image inspects as safe (the inspector never sets a brand reject code)
  SlotInspectionResult other_brand;
  other_brand.is_safe_to_boot = true;
  other_brand.found_brand = "daikin";

  SlotInspectionResult no_desc;
  no_desc.reject_code = REJECT_CODE_NO_DESCRIPTOR;

  SlotInspectionResult broken;  // unsafe with no specific code

  // Safe image: leave the boot target alone
  CHECK_FALSE(decide_ota_guard(safe, true).revert);

  // Unsafe image that was just activated: revert, with the reject code as reason
  // Brand switch: the guard leaves the new boot target alone
  CHECK_FALSE(decide_ota_guard(other_brand, true).revert);
  OtaGuardDecision d2 = decide_ota_guard(no_desc, true);
  CHECK(d2.revert);
  CHECK_EQ(std::string(d2.reason), "no_descriptor");
  OtaGuardDecision d3 = decide_ota_guard(broken, true);
  CHECK(d3.revert);
  CHECK_EQ(std::string(d3.reason), "invalid_image");

  // Boot target not pointing at the inspected slot (partition-table / bootloader OTA): nothing to revert
  CHECK_FALSE(decide_ota_guard(other_brand, false).revert);
  CHECK_FALSE(decide_ota_guard(no_desc, false).revert);
}

TEST_CASE(test_ota_rejected_event_payload) {
  EventDispatcher dispatcher;
  std::vector<std::map<std::string, std::string>> captured;
  dispatcher.set_event_sink([&](const std::string &event, const std::map<std::string, std::string> &data) {
    CHECK_EQ(event, std::string(HA_OPENHVAC_EVENT_NAME));
    captured.push_back(data);
  });

  // Immediate emission: no API connection required, nothing latched
  dispatcher.dispatch_ota_rejected({REJECT_CODE_INVALID_IMAGE, "mitsubishi", "hisense"});
  CHECK_EQ(captured.size(), 1u);
  CHECK_EQ(captured[0].at("event"), std::string("ota_rejected"));
  CHECK_EQ(captured[0].at("reason"), std::string("invalid_image"));
  CHECK_EQ(captured[0].at("found_brand"), std::string("mitsubishi"));
  CHECK_EQ(captured[0].at("running_brand"), std::string("hisense"));
  CHECK_FALSE(dispatcher.has_pending_boot_alerts());

  dispatcher.dispatch_ota_rejected({REJECT_CODE_NO_DESCRIPTOR, "none", "daikin"});
  CHECK_EQ(captured.size(), 2u);
  CHECK_EQ(captured[1].at("reason"), std::string("no_descriptor"));
  CHECK_EQ(captured[1].at("found_brand"), std::string("none"));
}
