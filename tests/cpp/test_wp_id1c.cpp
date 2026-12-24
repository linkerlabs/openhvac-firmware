// WP-ID-1c: device identity strings and the authenticity stream (`id_block`, `key_id`, `mac`, `id_source`) in `device_boot` and
// the `identity` telemetry subpath. The device streams the signed factory block; it does no crypto and never verifies it.
#include "framework/test_framework.h"
#include "test_board_helpers.h"
#include "key_recorder.h"
#include "mock_json.h"
#include "modules/events/event_dispatcher.h"
#include "modules/events/kv_payload.h"
#include "modules/events/openhvac_events.h"
#include "modules/hardware/board_descriptor.h"
#include "modules/hardware/hardware_identity.h"
#include "modules/lifecycle/system_evaluator.h"
#include "modules/platform_snapshot.h"
#include "modules/telemetry/device_boot.h"
#include "modules/telemetry/field_groups.h"
#include "modules/telemetry/telemetry_dispatcher.h"
#include "modules/utils/bounded_json_writer.h"
#include "modules/utils/system_info.h"
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <type_traits>
#include <vector>

using namespace esphome::openhvac_core;

namespace {

// Counts the bytes of the compact JSON object a writer would serialise: {"k":"v","n":1,"b":true}
struct JsonLen {
  size_t bytes{2};
  int fields{0};

  void sep() {
    if (this->fields++ > 0) {
      this->bytes++;
    }
  }
  void put(const char *key, const char *val) {
    this->sep();
    this->bytes += strlen(key) + 3 + strlen(val) + 2;
  }
  void put(const char *key, bool val) {
    this->sep();
    this->bytes += strlen(key) + 3 + (val ? 4 : 5);
  }
  template <typename T, typename std::enable_if<std::is_integral<T>::value && !std::is_same<T, bool>::value, int>::type = 0>
  void put(const char *key, T val) {
    this->sep();
    this->bytes += strlen(key) + 3 + std::to_string(static_cast<unsigned long>(val)).size();
  }
  void put_ref(const char *key, const char *val) { this->put(key, val); }
};

IdentityInputs factory_inputs(bool signed_block, uint8_t key_id = 0) {
  IdentityInputs in;
  in.factory_valid = true;
  in.factory = test_make_factory_block(1, 0, signed_block);
  in.factory.body.key_id = key_id;
  test_seal_factory_block(in.factory);
  return in;
}

std::string hex_of(const void *p, size_t n) {
  static const char *digits = "0123456789abcdef";
  const uint8_t *b = static_cast<const uint8_t *>(p);
  std::string out;
  for (size_t i = 0; i < n; i++) {
    out += digits[b[i] >> 4];
    out += digits[b[i] & 0x0F];
  }
  return out;
}

}  // namespace

// ==================================================================================================================
// Resolver and HardwareIdentity keep the raw block
// ==================================================================================================================

TEST_CASE(descriptor_keeps_the_raw_96_byte_block_and_key_id) {
  const IdentityInputs in7 = factory_inputs(true, 7);
  const BoardDescriptor d = resolve_board_descriptor(in7);
  CHECK(d.has_factory_block);
  CHECK_EQ(d.key_id, 7);
  CHECK_EQ(sizeof(d.factory_block), 96u);
  CHECK_EQ(std::string(hex_of(&d.factory_block, 96)), hex_of(&in7.factory, 96));
  CHECK(d.has_signature);

  // Unsigned: the block is present, the signature field is all zero, so the status is `unsigned`
  const BoardDescriptor u = resolve_board_descriptor(factory_inputs(false));
  CHECK(u.has_factory_block);
  CHECK_FALSE(u.has_signature);
  CHECK_EQ(std::string(evaluate_identity_verdict(u.unknown_revision, u.has_signature)), "unsigned");
}

TEST_CASE(efuse_wins_the_source_but_the_factory_block_is_still_streamed) {
  IdentityInputs in = factory_inputs(true, 3);
  in.efuse_valid = true;
  in.efuse = test_make_efuse(1, 0);
  const BoardDescriptor d = resolve_board_descriptor(in);
  CHECK(d.source == IdentitySource::EFUSE_OTP);
  CHECK(d.has_factory_block);
  CHECK_EQ(d.key_id, 3);

  IdentityInputs efuse_only;
  efuse_only.efuse_valid = true;
  efuse_only.efuse = test_make_efuse(1, 0);
  const BoardDescriptor e = resolve_board_descriptor(efuse_only);
  CHECK(e.source == IdentitySource::EFUSE_OTP);
  CHECK_FALSE(e.has_factory_block);
  CHECK_EQ(e.key_id, 0);
}

TEST_CASE(an_invalid_factory_block_is_not_streamed) {
  IdentityInputs in = factory_inputs(true);
  in.factory.hdr.magic = 0;
  const BoardDescriptor d = resolve_board_descriptor(in);
  CHECK_FALSE(d.has_factory_block);
}

TEST_CASE(hardware_identity_formats_the_whole_block_as_192_lowercase_hex_chars) {
  HardwareIdentity id;
  const IdentityInputs in = factory_inputs(true, 5);
  id.resolve(in);
  const std::string hex = id.get_id_block_hex();
  CHECK_EQ(hex.size(), 192u);
  CHECK_EQ(hex, hex_of(&in.factory, 96));
  CHECK_EQ(hex.substr(0, 8), "48564143");  // magic 0x43415648 little-endian: "HVAC"
  CHECK_EQ(id.get_key_id(), 5);
  const IdentitySnapshot s = id.snapshot();
  CHECK(s.id_block == id.get_id_block_hex());
  CHECK_EQ(s.key_id, 5);

  // A re-resolve without a factory block clears the hex
  IdentityInputs efuse_only;
  efuse_only.efuse_valid = true;
  efuse_only.efuse = test_make_efuse(1, 0);
  id.resolve(efuse_only);
  CHECK_EQ(std::string(id.get_id_block_hex()), "");
  CHECK_EQ(std::string(id.snapshot().id_block), "");
}

// ==================================================================================================================
// Display strings
// ==================================================================================================================

TEST_CASE(hw_sku_name_is_the_profile_part_number_or_unknown) {
  IdentitySnapshot s;
  CHECK_EQ(std::string(hw_sku_name(s)), "unknown");
  s.profile = find_board_profile("OH", 1, 0, false);
  CHECK_EQ(std::string(hw_sku_name(s)), "OH-ESP32-R10");
}

TEST_CASE(identity_source_name_covers_every_source) {
  CHECK_EQ(std::string(identity_source_name(1)), "eFuse (locked)");
  CHECK_EQ(std::string(identity_source_name(2)), "Factory data");
  CHECK_EQ(std::string(identity_source_name(3)), "Unprovisioned");
  CHECK_EQ(std::string(identity_source_name(0)), "Unknown");
  CHECK_EQ(std::string(identity_source_name(9)), "Unknown");
}

// ==================================================================================================================
// The `identity` telemetry subpath
// ==================================================================================================================

TEST_CASE(identity_slice_has_every_key_and_fits_the_640_byte_response) {
  HardwareIdentity id;
  const IdentityInputs in0 = factory_inputs(true, 0);
  id.resolve(in0);
  PlatformSnapshot snap;
  snap.identity = id.snapshot();
  const SystemVerdict v = SystemVerdict::evaluate(snap);

  MockJsonObject root;
  TelemetryDispatcher::populate_response(root, snap, "identity");
  for (const char *k : {"board_name", "board_rev", "hw_sku_name", "identity_status", "identity_source_name", "mac", "id_source",
                        "key_id", "id_block"}) {
    CHECK(root.has(k));
  }
  CHECK_EQ(root.size(), 9u);
  CHECK_EQ(root.get("id_block"), hex_of(&in0.factory, 96));
  CHECK_EQ(root.get("hw_sku_name"), "OH-ESP32-R10");
  CHECK_EQ(root.get("identity_status"), "signed");
  CHECK_EQ(root.get("identity_source_name"), "Factory data");
  CHECK_EQ(root.get("id_source"), "2");
  CHECK_EQ(root.get("key_id"), "0");
  CHECK_EQ(root.get("board_rev"), "1.0");

  // `mac` is the very function the events use and the jig signs
  CHECK_EQ(root.get("mac"), esphome::openhvac_core::system_info::get_mac_address());

  // Budget: the writer's conservative estimate and the exact serialised length both stay under ESPHome's 640-byte stack limit
  MockJsonObject scratch;
  auto w = make_bounded_writer<640>(scratch, "identity");
  IdentityTelemetrySlice::capture(snap, v).serialize(w);
  CHECK_FALSE(w.is_overflowed());
  CHECK(w.estimated_bytes() <= 640u);
  JsonLen len;
  IdentityTelemetrySlice::capture(snap, v).serialize(len);
  CHECK(len.bytes <= 639u);
  CHECK_EQ(len.bytes, 394u);  // exact compact JSON length with a block and the longest source name
}

TEST_CASE(identity_slice_omits_id_block_without_a_factory_block) {
  PlatformSnapshot snap;
  snap.identity.board_name = "openhvac";
  snap.identity.board_rev = "1.0";
  snap.identity.source = 1;  // eFuse only
  MockJsonObject root;
  TelemetryDispatcher::populate_response(root, snap, "identity");
  CHECK_FALSE(root.has("id_block"));
  CHECK_EQ(root.size(), 8u);
  CHECK_EQ(root.get("identity_source_name"), "eFuse (locked)");
  CHECK_EQ(root.get("hw_sku_name"), "unknown");  // no profile resolved in this snapshot
  CHECK_EQ(root.get("identity_status"), "unsigned");
}

TEST_CASE(identity_status_signed_means_only_that_a_signature_field_is_present) {
  CHECK_EQ(std::string(evaluate_identity_verdict(false, true)), "signed");
  CHECK_EQ(std::string(evaluate_identity_verdict(false, false)), "unsigned");
  // A block with an arbitrary non-zero "signature" is `signed` on the device: nothing is verified here
  HardwareIdentity id;
  id.resolve(factory_inputs(true));
  CHECK_EQ(std::string(evaluate_identity_verdict(id.is_unknown_revision(), id.is_hardware_signed())), "signed");
}

// ==================================================================================================================
// device_boot
// ==================================================================================================================

TEST_CASE(device_boot_carries_the_identity_keys_by_reference_and_fits_the_payload) {
  HardwareIdentity id;
  id.resolve(factory_inputs(true, 0));
  PlatformSnapshot snap;
  snap.identity = id.snapshot();
  const SystemVerdict v = SystemVerdict::evaluate(snap);

  EventPayload p;
  p.put(event_keys::MAC, "88:F1:55:93:63:A8");
  p.put(event_keys::EVENT, "device_boot");
  write_device_boot(snap, v, "9f3a1c07b2e4d658", p);
  CHECK_FALSE(p.overflow());
  CHECK(p.size() <= EventPayload::CAPACITY);
  CHECK_EQ(std::string(p.find("id_block")).size(), 192u);
  CHECK(p.find("id_block") == id.get_id_block_hex());  // stored by pointer, no 40-byte slot involved
  CHECK_EQ(std::string(p.find("hw_sku_name")), "OH-ESP32-R10");
  CHECK_EQ(std::string(p.find("identity_source_name")), "Factory data");
  CHECK_EQ(std::string(p.find("identity_status")), "signed");
  CHECK_EQ(std::string(p.find("id_source")), "2");
  CHECK_EQ(std::string(p.find("key_id")), "0");
  CHECK_EQ(std::string(p.find("board_rev")), "1.0");
  CHECK(p.find("mac") != nullptr);  // the common key the jig signs
}

TEST_CASE(resend_device_boot_sends_the_same_boot_again_through_the_checked_path) {
  EventDispatcher d;
  bool subscribed = true;
  int delivered_calls = 0;
  std::vector<std::string> boot_ids;
  d.set_connection_predicate([]() { return true; });
  d.set_checked_event_sink([&](const std::string &, const std::map<std::string, std::string> &data) {
    if (!subscribed) {
      return false;
    }
    boot_ids.push_back(data.at("boot_id"));
    return true;
  });
  d.set_device_boot_provider([](EventPayload &p) { p.put("boot_id", "0123456789abcdef"); });
  d.set_device_boot_delivered_callback([&]() { delivered_calls++; });

  d.on_client_connected();
  CHECK_EQ(boot_ids.size(), 1u);

  // HA suspects it lost it: the service re-sends the same boot, acknowledged again
  d.request_device_boot();
  CHECK_EQ(boot_ids.size(), 2u);
  CHECK_EQ(boot_ids[1], "0123456789abcdef");
  CHECK_EQ(delivered_calls, 2);
  CHECK_FALSE(d.has_pending_device_boot());

  // Not subscribed yet: it stays pending and goes out when a client subscribes
  subscribed = false;
  d.request_device_boot();
  CHECK(d.has_pending_device_boot());
  CHECK_EQ(boot_ids.size(), 2u);
  subscribed = true;
  d.loop(5000);
  CHECK_EQ(boot_ids.size(), 3u);
}

TEST_CASE(identity_writers_put_the_same_keys_through_every_sink) {
  const std::string block(192, 'b');
  const IdentityNamesView names{"openhvac", "1.0", "OH-ESP32-R10", "signed", "Factory data"};
  const AuthenticityView auth{2, 0, block.c_str()};

  KeyRecorder rec;
  write_identity_names(names, rec);
  write_authenticity(auth, rec);
  EventPayload payload;
  write_identity_names(names, payload);
  write_authenticity(auth, payload);
  MockJsonObject root;
  auto w = make_bounded_writer<640>(root, "t");
  write_identity_names(names, w);
  write_authenticity(auth, w);

  CHECK_EQ(rec.keys.size(), 8u);
  CHECK_EQ(payload.size(), 8u);
  CHECK_EQ(root.size(), 8u);
  for (size_t i = 0; i < rec.keys.size(); i++) {
    CHECK_EQ(std::string(payload.key_at(i)), rec.keys[i]);
    CHECK(root.has(rec.keys[i]));
  }

  // Without a block only id_block disappears
  const AuthenticityView none{1, 0, ""};
  KeyRecorder rec2;
  write_authenticity(none, rec2);
  CHECK_EQ(rec2.keys.size(), 2u);
}
