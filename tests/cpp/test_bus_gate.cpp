// Which board may use the HVAC bus: the decision, the uart_set_pin gate, what a refused board does without a pin map,
// and the image model check of updates.
#include "framework/test_framework.h"
#include "test_board_helpers.h"
#include "diag_server_mock.h"
#include "modules/hardware/board_descriptor.h"
#include "modules/hardware/board_variants.h"
#include "modules/hardware/factory_calibration.h"
#include "modules/hardware/hardware_identity.h"
#include "modules/hardware/openhvac_descriptor.h"
#include "modules/hvac/uart_sandbox.h"
#include "modules/lifecycle/ota_slot_manager.h"
#include "modules/lifecycle/system_evaluator.h"
#include "modules/platform_snapshot.h"
#include "modules/power/power_monitor.h"
#include "modules/telemetry/boot_banner.h"

#include <string>
#include <vector>

using namespace esphome::openhvac_core;

namespace {

IdentityInputs label(uint8_t major, uint8_t minor, uint32_t flags = 0, const char *model = "OH") {
  IdentityInputs in;
  in.factory_valid = true;
  in.factory = test_make_factory_block(major, minor, false);
  in.factory.body.hw_flags = flags;
  in.factory.body.sku[0] = model[0];
  in.factory.body.sku[1] = model[1];
  test_seal_factory_block(in.factory);
  return in;
}

IdentityInputs with_efuse(IdentityInputs in, uint8_t major, uint8_t minor, uint8_t flags = 0, const char *model = "OH") {
  in.efuse_valid = true;
  in.efuse = test_make_efuse(major, minor);
  in.efuse.hw_flags = flags;
  in.efuse.model[0] = model[0];
  in.efuse.model[1] = model[1];
  test_seal_efuse(in.efuse);
  return in;
}

BusVerdict verdict(const IdentityInputs &in) { return evaluate_hvac_bus(resolve_board_descriptor(in)); }

// Fakes behind the uart_set_pin wrapper.
struct PinCall {
  int uart, tx, rx;
};
std::vector<PinCall> g_pin_calls;
std::vector<uint32_t> g_inversions;
BusVerdict g_verdict = BusVerdict::ALLOWED;
int g_verdict_asked = 0;

const UartPinPorts PORTS{
    [](int uart, int tx, int rx, int, int) -> int {
      g_pin_calls.push_back({uart, tx, rx});
      return 0;
    },
    [](int, uint32_t mask) { g_inversions.push_back(mask); },
    []() {
      g_verdict_asked++;
      return g_verdict;
    },
    []() -> const BoardProfile * {
      return g_verdict == BusVerdict::ALLOWED ? find_board_profile("OH", 1, 0, false) : nullptr;
    },
};

void reset_gate(BusVerdict v) {
  UartSandbox::reset_counters();
  g_pin_calls.clear();
  g_inversions.clear();
  g_verdict = v;
  g_verdict_asked = 0;
}

int g_reads = 0;
IdentityInputs counting_reader() {
  g_reads++;
  return label(1, 0);
}

}  // namespace

TEST_CASE(bus_allowed_only_for_the_known_and_supported_board) {
  CHECK(verdict(label(1, 0)) == BusVerdict::ALLOWED);
  CHECK(verdict(label(1, 0, HW_FLAG_EXTERNAL_ANTENNA)) == BusVerdict::ALLOWED);
  CHECK(verdict(with_efuse(label(1, 0), 1, 0)) == BusVerdict::ALLOWED);
  for (int bit = 8; bit < 32; bit++) CHECK(verdict(label(1, 0, 1u << bit)) == BusVerdict::ALLOWED);

  CHECK(hvac_pin_profile(resolve_board_descriptor(label(1, 0))) == find_board_profile("OH", 1, 0, false));
  CHECK(find_board_profile("OH", 1, 0, false)->bus_supported);
  CHECK_FALSE(find_board_profile("OH", 1, 1, false)->bus_supported);
}

TEST_CASE(bus_refused_with_a_reason_for_every_other_board) {
  CHECK(verdict(IdentityInputs{}) == BusVerdict::NOT_PROVISIONED);
  CHECK(verdict(with_efuse(label(1, 0), 1, 0, 0, "OT")) == BusVerdict::MODEL_CONFLICT);
  CHECK(verdict(with_efuse(label(1, 0), 1, 1)) == BusVerdict::REVISION_CONFLICT);
  CHECK(verdict(with_efuse(label(1, 0), 1, 0, 0x08)) == BusVerdict::FLAGS_CONFLICT);
  CHECK(verdict(label(1, 0, 0, "OT")) == BusVerdict::UNKNOWN_MODEL);
  CHECK(verdict(label(1, 0, 0, "ZZ")) == BusVerdict::UNKNOWN_MODEL);
  CHECK(verdict(label(2, 0)) == BusVerdict::UNKNOWN_REVISION);
  CHECK(verdict(label(1, 1)) == BusVerdict::REVISION_NOT_SUPPORTED);
  CHECK(verdict(label(1, 1, HW_FLAG_RS485_TRANSCEIVER)) == BusVerdict::REVISION_NOT_SUPPORTED);
  for (int bit : {0, 2, 4, 5, 6, 7}) CHECK(verdict(label(1, 0, 1u << bit)) == BusVerdict::UNKNOWN_HW_FLAG);
  CHECK(verdict(label(1, 0, HW_FLAG_RS485_TRANSCEIVER)) == BusVerdict::RS485_NOT_SUPPORTED);
  // eFuse alone is judged the same way
  IdentityInputs e = with_efuse(IdentityInputs{}, 1, 0, HW_FLAG_RS485_TRANSCEIVER);
  CHECK(verdict(e) == BusVerdict::RS485_NOT_SUPPORTED);
  for (int bit : {0, 2, 4}) {  // reserved bits
    const uint8_t flags = static_cast<uint8_t>(1u << bit);
    CHECK(verdict(with_efuse(IdentityInputs{}, 1, 0, flags)) == BusVerdict::UNKNOWN_HW_FLAG);
  }
}

TEST_CASE(bus_reasons_have_an_order_and_distinct_texts) {
  // Everything wrong at once: the reasons disappear one by one in this order.
  BoardDescriptor d = resolve_board_descriptor(label(1, 1, 0x20 | 0x13));
  d.model_conflict = d.revision_conflict = d.hw_flags_conflict = true;
  d.unknown_model = d.unknown_revision = true;
  CHECK(evaluate_hvac_bus(d) == BusVerdict::MODEL_CONFLICT);
  d.model_conflict = false;
  CHECK(evaluate_hvac_bus(d) == BusVerdict::REVISION_CONFLICT);
  d.revision_conflict = false;
  CHECK(evaluate_hvac_bus(d) == BusVerdict::FLAGS_CONFLICT);
  d.hw_flags_conflict = false;
  CHECK(evaluate_hvac_bus(d) == BusVerdict::UNKNOWN_MODEL);
  d.unknown_model = false;
  CHECK(evaluate_hvac_bus(d) == BusVerdict::UNKNOWN_REVISION);
  d.unknown_revision = false;
  CHECK(evaluate_hvac_bus(d) == BusVerdict::REVISION_NOT_SUPPORTED);
  d.profile = find_board_profile("OH", 1, 0, false);
  CHECK(evaluate_hvac_bus(d) == BusVerdict::UNKNOWN_HW_FLAG);
  d.unknown_hw_flags = false;
  CHECK(evaluate_hvac_bus(d) == BusVerdict::RS485_NOT_SUPPORTED);
  d.hw_flags = HW_FLAG_EXTERNAL_ANTENNA;
  CHECK(evaluate_hvac_bus(d) == BusVerdict::ALLOWED);

  std::vector<std::string> texts;
  for (int v = 0; v <= static_cast<int>(BusVerdict::RS485_NOT_SUPPORTED); v++) {
    const std::string text = bus_verdict_text(static_cast<BusVerdict>(v));
    CHECK(text != "unknown reason");
    CHECK(text.size() <= 48);
    for (const auto &other : texts) CHECK(other != text);
    texts.push_back(text);
  }
}

TEST_CASE(identity_is_read_once_whoever_asks_first) {
  g_reads = 0;
  HardwareIdentity id;
  id.ensure_resolved(&counting_reader);  // the UART gate
  id.ensure_resolved(&counting_reader);  // the core
  id.ensure_resolved(&counting_reader);
  CHECK_EQ(g_reads, 1);
  CHECK(id.get_bus_verdict() == BusVerdict::ALLOWED);

  HardwareIdentity resolved;
  resolved.resolve(label(1, 1));
  resolved.ensure_resolved(&counting_reader);
  CHECK_EQ(g_reads, 1);
  CHECK(&device_identity() == &device_identity());
}

TEST_CASE(gate_refuses_first_repeated_and_redirected_calls) {
  reset_gate(BusVerdict::REVISION_NOT_SUPPORTED);
  CHECK_EQ(UartSandbox::set_pin(PORTS, 1, 17, 16, -1, -1), 0);  // ESPHome's own call
  CHECK_EQ(UartSandbox::set_pin(PORTS, 1, 17, 16, -1, -1), 0);  // a driver retries
  CHECK_EQ(UartSandbox::set_pin(PORTS, 0, 17, 16, -1, -1), 0);  // redirected from UART0
  CHECK_EQ(UartSandbox::set_pin(PORTS, 2, 17, 16, -1, -1), 0);  // another port
  CHECK_EQ(UartSandbox::set_pin(PORTS, 1, 1, 3, -1, -1), 0);    // protected pins: not connected either
  CHECK(g_pin_calls.empty());
  CHECK(g_inversions.empty());
  CHECK_EQ(UartSandbox::get_refused_pin_assignment_count(), 5u);
  CHECK_EQ(UartSandbox::get_redirected_pin_reconfig_count(), 0u);
}

TEST_CASE(gate_leaves_the_console_alone) {
  reset_gate(BusVerdict::NOT_PROVISIONED);
  CHECK_EQ(UartSandbox::set_pin(PORTS, 0, 1, 3, -1, -1), 0);
  CHECK_EQ(UartSandbox::set_pin(PORTS, 0, -1, -1, -1, -1), 0);
  CHECK_EQ(g_pin_calls.size(), 2u);
  CHECK_EQ(g_pin_calls[0].uart, 0);
  CHECK_EQ(g_verdict_asked, 0);  // the console never makes the identity be read
  CHECK_EQ(UartSandbox::get_refused_pin_assignment_count(), 0u);
}

TEST_CASE(gate_on_an_allowed_board_behaves_as_before) {
  reset_gate(BusVerdict::ALLOWED);
  CHECK_EQ(UartSandbox::set_pin(PORTS, 1, 17, 16, -1, -1), 0);
  CHECK_EQ(UartSandbox::set_pin(PORTS, 0, 1, 2, -1, -1), 0);  // rogue: redirected, TX 1 -> 17, RX 2 -> 16
  CHECK_EQ(g_pin_calls.size(), 2u);
  CHECK_EQ(g_pin_calls[1].uart, 1);
  CHECK_EQ(g_pin_calls[1].tx, 17);
  CHECK_EQ(g_pin_calls[1].rx, 16);
  CHECK_EQ(UartSandbox::get_redirected_pin_reconfig_count(), 1u);
  CHECK_EQ(UartSandbox::set_pin(PORTS, 1, 17, 33, -1, -1), 0x102);  // ESP_ERR_INVALID_ARG, as before
  CHECK_EQ(g_pin_calls.size(), 2u);
  CHECK(g_inversions.empty());
  UartSandbox::apply_line_settings(PORTS, {true, true});
  g_inversions.clear();
  CHECK_EQ(UartSandbox::set_pin(PORTS, 1, 17, 16, -1, -1), 0);
  CHECK_EQ(g_inversions.size(), 1u);
  UartSandbox::reset_counters();
}

TEST_CASE(refused_board_has_no_pin_map_no_reading_and_no_fault) {
  for (const IdentityInputs &in : {label(1, 1), label(2, 0), label(1, 0, HW_FLAG_RS485_TRANSCEIVER)}) {
    HardwareIdentity id;
    id.resolve(in);
    CHECK(id.get_pin_profile() == nullptr);
    CHECK(std::string(id.get_board_rev()) != "");
    CHECK_EQ(std::string(id.get_newest_known_rev()), "1.1");

    PowerMonitor power;
    power.setup(id.get_pin_profile());
    power.loop(1000);
    power.sample_post_rf();
    CHECK_FALSE(power.has_pin_map());
    CHECK_FALSE(power.is_fault());
    CHECK_EQ(power.get_last_voltage_mv(), 0u);
    CHECK_EQ(power.get_max_dip_mv(), 0);
    CHECK_EQ(power.snapshot().divider, 0.0f);
    CHECK(evaluate_hardware_safe(power.is_fault()));

    const CalibrationResult cal = FactoryCalibration::execute_self_calibration(id.get_pin_profile(), -1);
    CHECK(cal.executed);
    CHECK_FALSE(cal.success);
  }
}

TEST_CASE(banner_says_why_the_bus_is_off) {
  HardwareIdentity id;
  id.resolve(label(1, 1));
  PlatformSnapshot snap;
  snap.identity = id.snapshot();
  DiagServer diag;
  openhvac_test::clear_diag_capture();
  BootBanner::dump(snap, &diag);
  std::string out = openhvac_test::get_diag_sent_text();
  CHECK(out.find("*** NOTICE: HVAC BUS OFF: PCB revision not supported yet") != std::string::npos);
  CHECK(out.find("Rev 1.1 [OH-ESP32-R11] (pins not used)") != std::string::npos);
  CHECK(out.find("none (no pin map in use") != std::string::npos);
  CHECK(out.find("ADC: GPIO") == std::string::npos);
  CHECK(out.find("Power Topology") == std::string::npos);

  id.resolve(label(1, 0));
  snap.identity = id.snapshot();
  openhvac_test::clear_diag_capture();
  BootBanner::dump(snap, &diag);
  out = openhvac_test::get_diag_sent_text();
  CHECK(out.find("HVAC BUS OFF") == std::string::npos);
  CHECK(out.find("(ADC: GPIO33 | Divider: 2.00)") != std::string::npos);
}

// --- Image model check ---

namespace {

uint8_t g_family = IMAGE_FAMILY_OPENHVAC;

SlotInspectionResult slot_with_family() {
  SlotInspectionResult res;
  res.is_valid = true;
  res.is_safe_to_boot = true;
  res.inactive_slot = "ota_1";
  res.hw_family = g_family;
  return res;
}

}  // namespace

TEST_CASE(this_image_is_for_model_oh) {
  CHECK_EQ(G_OPENHVAC_DESCRIPTOR.hw_family, 1u);
  CHECK_EQ(IMAGE_FAMILY_OPENHVAC, 1u);
}

TEST_CASE(update_is_refused_for_another_or_unknown_model) {
  const struct {
    const char *board;
    uint8_t family;
    bool ok;
  } cases[] = {{"OH", 1, true}, {"OH", 2, false}, {"OH", 0, false}, {"OH", 255, false},
               {"OT", 1, false}, {"OT", 2, false}, {"ZZ", 1, false}};
  for (const auto &c : cases) {
    const char model[2] = {c.board[0], c.board[1]};
    OtaSlotManager manager;
    manager.set_board_model(model);
    manager.set_slot_inspector(&slot_with_family);
    g_family = c.family;
    for (const SlotInspectionResult &res : {manager.inspect_inactive_slot(), manager.inspect_inactive_slot_after_ota()}) {
      CHECK_EQ(res.is_safe_to_boot, c.ok);
      const OtaGuardDecision d = decide_ota_guard(res, true);
      CHECK_EQ(d.revert, !c.ok);
      CHECK_EQ(std::string(d.reason), c.ok ? "" : "wrong_model");
    }
    CHECK_EQ(manager.is_swap_ready(), c.ok);  // the slot swap uses the same inspection
  }
  g_family = IMAGE_FAMILY_OPENHVAC;
}

TEST_CASE(model_check_keeps_an_earlier_reason) {
  const char model[2] = {'O', 'H'};
  SlotInspectionResult res;
  res.reject_code = REJECT_CODE_NO_DESCRIPTOR;
  apply_image_model_check(res, model);
  CHECK_EQ(res.reject_code, std::string(REJECT_CODE_NO_DESCRIPTOR));
}
