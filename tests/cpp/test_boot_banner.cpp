#include "framework/test_framework.h"
#include "test_board_helpers.h"
#include "diag_server_mock.h"
#include "modules/telemetry/boot_banner.h"
#include "modules/utils/system_info.h"
#include "modules/platform_snapshot.h"
#include "modules/hardware/hardware_identity.h"
#include "modules/power/power_monitor.h"
#include "modules/hvac/bus_monitor.h"
#include "modules/lifecycle/system_lifecycle.h"
#include "modules/lifecycle/firmware_history.h"
#include "modules/lifecycle/boot_qualifier.h"
#include "modules/lifecycle/restart_diagnostics.h"
#include "esphome/core/hal.h"
#include "modules/lifecycle/ota_slot_manager.h"
#include "modules/utils/system_health.h"

#include <cstdio>
#include <string>

#ifdef _WIN32
#include <io.h>
#define OH_DUP _dup
#define OH_DUP2 _dup2
#define OH_CLOSE _close
#define OH_FILENO _fileno
#else
#include <unistd.h>
#define OH_DUP dup
#define OH_DUP2 dup2
#define OH_CLOSE close
#define OH_FILENO fileno
#endif

using namespace esphome::openhvac_core;

namespace {

class FixedNetwork : public system_info::INetworkStatusProvider {
 public:
  system_info::NetworkStatus get_network_status() const override {
    system_info::NetworkStatus s;
    s.ip = "192.168.1.50";
    s.ssid = "TestNet";
    s.rssi = -55;
    s.connected = true;
    return s;
  }
};

// Everything the banner is allowed to see, built from fixed inputs.
struct BannerFixture {
  FixedNetwork net;
  HardwareIdentity identity;
  PowerMonitor power;
  BusMonitor bus;
  SystemLifecycle lifecycle;

  BannerFixture() {
    system_info::set_network_status_provider(&net);
    IdentityInputs in;
    in.factory_valid = true;
    in.factory = test_make_factory_block(1, 0, true);
    identity.resolve(in);
    power.init(identity.get_profile());
    lifecycle.record_wifi_connected(1234, -55);
    UartErrorCounters errs;
    errs.framing = 1;
    errs.parity = 2;
    errs.fifo_overflow = 3;
    errs.break_detect = 4;
    bus.set_error_counters_for_test(errs);
  }

  // Same assembly the core performs; the banner only ever sees this value.
  PlatformSnapshot snap() const {
    PlatformSnapshot s;
    s.power = power.snapshot();
    s.bus = bus.snapshot();
    s.lifecycle = lifecycle.snapshot();
    s.identity = identity.snapshot();
    s.health.wifi_rssi = -55;
    return s;
  }

  ~BannerFixture() { system_info::set_network_status_provider(nullptr); }
};

// Runs fn with stdout redirected into a temp file and returns what was written.
template <typename F>
std::string capture_stdout(F fn) {
  std::fflush(stdout);
  int saved = OH_DUP(OH_FILENO(stdout));
  std::FILE *tmp = std::tmpfile();
  OH_DUP2(OH_FILENO(tmp), OH_FILENO(stdout));
  fn();
  std::fflush(stdout);
  OH_DUP2(saved, OH_FILENO(stdout));
  OH_CLOSE(saved);
  std::string out;
  std::rewind(tmp);
  char buf[512];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof(buf), tmp)) > 0) {
    out.append(buf, n);
  }
  std::fclose(tmp);
  return out;
}

bool contains(const std::string &hay, const std::string &needle) {
  return hay.find(needle) != std::string::npos;
}

std::string tcp_dump(BannerFixture &f) {
  DiagServer diag;
  openhvac_test::clear_diag_capture();
  BootBanner::dump(f.snap(), &diag);
  return openhvac_test::get_diag_sent_text();
}

}  // namespace

TEST_CASE(test_banner_boot_token_is_stable_for_jig) {
  BannerFixture f;
  const std::string out = tcp_dump(f);

  // The factory jig parses this line verbatim: field order and formats must not drift.
  const std::string expected_prefix =
      "[OPENHVAC:BOOT] mac=AA:BB:CC:DD:EE:FF rev=1.0 variant=0 batch=2026-W12 efuse_crc=0x0000 signed=1 reset=";
  CHECK(contains(out, expected_prefix));
  CHECK(contains(out, " slot=ota_0 sha=00000000 flash_kb=4096 hw=0x00 model=OH\r\n\r\n"));
}

// A stored model byte that is not a letter or a digit never reaches a line.
TEST_CASE(test_banner_never_prints_an_unsafe_model_byte) {
  const struct {
    char first, second;
    const char *printed;
  } cases[] = {{'\r', '\n', "??"}, {'\0', 'H', "?H"}, {'O', ' ', "O?"}, {'=', '\x80', "??"}, {'O', 'T', "OT"}};
  for (const auto &c : cases) {
    BannerFixture f;
    IdentityInputs in;
    in.factory_valid = true;
    in.factory = test_make_factory_block(1, 0, false);
    in.factory.body.sku[0] = c.first;
    in.factory.body.sku[1] = c.second;
    test_seal_factory_block(in.factory);
    f.identity.resolve(in);

    const std::string out = tcp_dump(f);
    const std::string printed = c.printed;
    CHECK(contains(out, " flash_kb=4096 hw=0x00 model=" + printed + "\r\n\r\n"));
    CHECK(contains(out, " | Model: " + printed + "\r\n"));
    CHECK(contains(out, "*** NOTICE: UNKNOWN MODEL (" + printed + ")\r\n"
                        "*** This firmware is for model OH. Update firmware.\r\n"));
  }
}

TEST_CASE(test_banner_reports_a_model_conflict_and_an_unknown_flag) {
  BannerFixture f;
  IdentityInputs in;
  in.efuse_valid = true;
  in.efuse = test_make_efuse(1, 0);
  in.efuse.hw_flags = 0x20;
  test_seal_efuse(in.efuse);
  in.factory_valid = true;
  in.factory = test_make_factory_block(1, 0, false);
  in.factory.body.sku[1] = 'T';
  in.factory.body.hw_flags = 0x20;
  test_seal_factory_block(in.factory);
  f.identity.resolve(in);

  const std::string out = tcp_dump(f);
  CHECK(contains(out, " hw=0x20 model=OH\r\n\r\n"));
  CHECK(contains(out, "*** NOTICE: MODEL CONFLICT between eFuse and factory_data.\r\n"
                      "*** eFuse wins: model OH. Nothing is rewritten.\r\n"));
  CHECK(contains(out, "*** NOTICE: UNKNOWN HARDWARE FLAG (flags 0x20)\r\n"
                      "*** This firmware does not know all fitted parts. Update firmware.\r\n"));
  CHECK_FALSE(contains(out, "UNKNOWN MODEL"));
  CHECK_FALSE(contains(out, "FLAGS CONFLICT"));
}

// The printed line must be, byte for byte, an example of contract/factory_data.json: the jig's parser is tested on those.
TEST_CASE(test_banner_boot_token_is_the_contract_example) {
  const std::string contract = test_read_factory_contract();
  CHECK(!contract.empty());
  for (const bool burned : {true, false}) {
    BannerFixture f;
    IdentityInputs in;
    in.factory_valid = true;
    in.factory = test_make_factory_block(1, 0, true, 26, 50);
    in.factory.body.hw_flags = burned ? 0x0A : 0x08;
    test_seal_factory_block(in.factory);
    if (burned) {
      in.efuse_valid = true;
      in.efuse = test_make_efuse(1, 0, 26, 50);
      in.efuse.hw_flags = 0x0A;
      in.efuse.crc16 = calculate_identity_crc16(in.efuse);
    }
    f.identity.resolve(in);
    PlatformSnapshot snap = f.snap();
    snap.lifecycle.reset_code = 1;  // ESP_RST_POWERON

    DiagServer diag;
    openhvac_test::clear_diag_capture();
    BootBanner::dump(snap, &diag);
    const std::string out = openhvac_test::get_diag_sent_text();
    const size_t start = out.find("[OPENHVAC:BOOT]");
    CHECK(start != std::string::npos);
    if (start == std::string::npos) return;
    const std::string line = out.substr(start, out.find("\r\n", start) - start);
    CHECK(contains(contract, "\"line\": \"" + line + "\""));
  }
}

TEST_CASE(test_banner_tcp_kv_lines_and_crlf) {
  BannerFixture f;
  const std::string out = tcp_dump(f);

  // ASCII art header, CRLF-normalised for the TCP client
  CHECK(out.rfind("\r\n========", 0) == 0);
  CHECK(contains(out, "| |  | | |__) | |__  |  \\| | | |__| |\\ \\ / / _ \\| |     \r\n"));

  // No bare line feed anywhere on TCP
  for (size_t i = 0; i < out.size(); i++) {
    if (out[i] == '\n') {
      CHECK(i > 0 && out[i - 1] == '\r');
    }
  }

  const std::string ver = std::string("v") + system_info::get_firmware_version() + " (" + system_info::get_brand() + ")";
  CHECK(contains(out, " Firmware Version : " + ver + "\r\n"));
  CHECK(contains(out, " IP Address       : 192.168.1.50\r\n"));
  CHECK(contains(out, " Diagnostic Link  : Active TCP Stream [Port 8888]\r\n"));
  CHECK(contains(out, " Hardware Variant : Rev 1.0 [OH-ESP32-R10] (ADC: GPIO33 | Divider: 2.00)\r\n"));
  CHECK(contains(out, " Silicon Identity : factory_data | Batch: 2026-W12 | Model: OH\r\n"));
  CHECK(contains(out, " Signature        : 5a5a5a5a5a5a5a5a... [signature present, not verified on device]\r\n"));
  CHECK(contains(out, " Hardware Divider : Ratio=2.00x (from board profile)\r\n"));
  CHECK(contains(out, " Build Timestamp  : "));
  CHECK(contains(out, " Active Boot Slot : ota_0\r\n"));
  CHECK(contains(out, " Device Base MAC  : AA:BB:CC:DD:EE:FF\r\n"));
  CHECK(contains(out, " Radio Status     : Enabled (Normal Operation)\r\n"));
  CHECK(contains(out, " Boot Cycle Count : "));
  CHECK(contains(out, " HVAC Bus Comms   : WAITING / TIMEOUT (response pending)\r\n"));
  CHECK(contains(out, " Network Link     : Associated in 1234 ms | Initial RSSI: -55 dBm\r\n"));
  CHECK(contains(out, " HVAC UART Bus    : Port 1 (TX=GPIO17 | RX=GPIO16)\r\n"));
  CHECK(contains(out, " Status Indicator : LED=GPIO2\r\n"));
  CHECK(contains(out, " Rail Monitor ADC : ADC=GPIO33\r\n"));
  CHECK(contains(out, " Factory Diag Port: TX=GPIO1 | RX=GPIO3 (115200 baud)\r\n"));
  CHECK(contains(out, "========================================================\r\n"));
  CHECK_FALSE(contains(out, "NOTICE"));
}

TEST_CASE(test_banner_shows_the_crc_of_an_efuse_identity) {
  BannerFixture f;
  IdentityInputs in;
  in.efuse_valid = true;
  in.efuse = test_make_efuse(1, 0);
  f.identity.resolve(in);

  char expected[64];
  snprintf(expected, sizeof(expected), " Silicon Identity : eFuse (locked) [CRC: 0x%04X] | ", in.efuse.crc16);
  CHECK(contains(tcp_dump(f), expected));
}

TEST_CASE(test_banner_reports_the_flags_in_use_and_a_flags_conflict) {
  BannerFixture f;
  IdentityInputs in;
  in.efuse_valid = true;
  in.efuse = test_make_efuse(1, 0);
  in.efuse.hw_flags = 0x0A;
  in.efuse.crc16 = calculate_identity_crc16(in.efuse);
  in.factory_valid = true;
  in.factory = test_make_factory_block(1, 0, false);
  f.identity.resolve(in);

  const std::string out = tcp_dump(f);
  CHECK(contains(out, " flash_kb=4096 hw=0x0A model=OH\r\n\r\n"));
  CHECK(contains(out, "*** NOTICE: HARDWARE FLAGS CONFLICT between eFuse and factory_data.\r\n"
                      "*** eFuse wins: running with flags 0x0A. Nothing is rewritten.\r\n"));
}

TEST_CASE(test_banner_uart_sink_prefixes_and_flushes) {
  BannerFixture f;
  const std::string out = capture_stdout([&]() { BootBanner::dump(f.snap(), nullptr); });

  CHECK(contains(out, "[OPENHVAC:BOOT] mac=AA:BB:CC:DD:EE:FF rev=1.0 variant=0 batch=2026-W12"));
  CHECK(contains(out, "[I][openhvac.banner]: IP Address       : 192.168.1.50\r\n"));
  CHECK(contains(out, "[I][openhvac.banner]: Diagnostic Link  : Local Console [UART0 @ 115200]\r\n"));
  CHECK(contains(out, "[I][openhvac.banner]: Signature        : 5a5a5a5a5a5a5a5a... [signature present, not verified on device]\r\n"));
  CHECK(contains(out, "[I][openhvac.banner]: --------------------------------------------------------\r\n"));
  CHECK(contains(out, "[I][openhvac.banner]: ========================================================\r\n"));
}

TEST_CASE(test_banner_unknown_revision_and_conflict_notices) {
  BannerFixture f;
  IdentityInputs in;
  in.efuse_valid = true;
  in.efuse = test_make_efuse(9, 9);
  in.factory_valid = true;
  in.factory = test_make_factory_block(1, 0, false);
  f.identity.resolve(in);
  CHECK(f.identity.is_unknown_revision());
  CHECK(f.identity.has_revision_conflict());

  const std::string out = tcp_dump(f);
  const std::string stars(70, '*');
  CHECK(contains(out, "\r\n" + stars + "\r\n*** NOTICE: UNKNOWN HARDWARE REVISION (Rev 9.9)\r\n"
                       "*** The newest revision this firmware knows is 1.1. Update firmware.\r\n"));
  CHECK(contains(out, "*** NOTICE: REVISION CONFLICT between eFuse and factory_data.\r\n"
                       "*** eFuse wins: running as Rev 9.9. Nothing is rewritten.\r\n" + stars + "\r\n\r\n"));
}

TEST_CASE(test_banner_wifi_online_token_and_box) {
  BannerFixture f;
  DiagServer diag;
  openhvac_test::clear_diag_capture();
  BootBanner::dump_wifi_connected(f.snap(), &diag);
  const std::string out = openhvac_test::get_diag_sent_text();

  CHECK(out.rfind("\r\n[OPENHVAC:WIFI_ONLINE] ip=192.168.1.50 rssi=-55 ssid=\"TestNet\" assoc_ms=1234 rail_dip_mv=0 port=8888\r\n", 0) == 0);
  CHECK(contains(out, " >>> OPENHVAC NETWORK LINK ESTABLISHED <<<\r\n"));
  CHECK(contains(out, " Assigned IPv4    : 192.168.1.50\r\n"));
  CHECK(contains(out, " Connected SSID   : TestNet (RSSI: -55 dBm)\r\n"));
  CHECK(contains(out, " Assoc Latency    : 1234 ms\r\n"));
  CHECK(contains(out, " Out-of-Band Diag : TCP Stream [Port 8888]\r\n"));
  CHECK(contains(out, " Connect Command  : python build.py --sniff 192.168.1.50\r\n"));
  CHECK(out.size() >= 2 && out.substr(out.size() - 2) == "\r\n");

  const std::string uart = capture_stdout([&]() { BootBanner::dump_wifi_connected(f.snap(), nullptr); });
  CHECK(uart.rfind("\r\n[OPENHVAC:WIFI_ONLINE] ip=192.168.1.50", 0) == 0);
  CHECK(contains(uart, " >>> OPENHVAC NETWORK LINK ESTABLISHED <<<\n"));
  CHECK(contains(uart, " Assoc Latency    : 1234 ms\n"));
}

TEST_CASE(test_banner_wifi_online_says_the_port_is_off_in_safe_recovery) {
  BannerFixture f;
  DiagServer diag;
  openhvac_test::clear_diag_capture();
  PlatformSnapshot snap = f.snap();
  snap.lifecycle.safe_recovery = true;
  BootBanner::dump_wifi_connected(snap, &diag);
  const std::string out = openhvac_test::get_diag_sent_text();
  CHECK(contains(out, " port=0\r\n"));
  CHECK(contains(out, " Out-of-Band Diag : Off in Safe Recovery\r\n"));
  CHECK_FALSE(contains(out, "--sniff"));
}

TEST_CASE(test_banner_hvac_online_token_and_box) {
  BannerFixture f;
  DiagServer diag;
  openhvac_test::clear_diag_capture();
  BootBanner::dump_hvac_connected(f.snap(), &diag);
  const std::string out = openhvac_test::get_diag_sent_text();

  const std::string token = std::string("\r\n[OPENHVAC:HVAC_ONLINE] brand=") + system_info::get_brand() +
                            " port=1 tx_pin=GPIO17 rx_pin=GPIO16 latency_ms=0\r\n";
  CHECK(out.rfind(token, 0) == 0);
  CHECK(contains(out, " >>> OPENHVAC HVAC BUS LINK ESTABLISHED <<<\r\n"));
  CHECK(contains(out, " UART Physical    : Port 1 (TX=GPIO17 | RX=GPIO16)\r\n"));
  CHECK(contains(out, " Response Latency : 0 ms\r\n"));
  CHECK(contains(out, " Level Shifter    : VERIFIED OK\r\n"));

  const std::string uart = capture_stdout([&]() { BootBanner::dump_hvac_connected(f.snap(), nullptr); });
  CHECK(uart.rfind(token, 0) == 0);
  CHECK(contains(uart, " Level Shifter    : VERIFIED OK\n"));
}

TEST_CASE(test_banner_health_compact_line_is_stable) {
  SystemHealthTelemetry h{};
  h.heap = MetricSnapshot<uint32_t>::single(100 * 1024);
  h.max_block = MetricSnapshot<uint32_t>::single(50 * 1024);
  h.rail = MetricSnapshot<float>::single(3.30f);
  h.loop = MetricSnapshot<uint32_t>::single(7);
  h.rssi = MetricSnapshot<int8_t>::single(-60);
  h.lifetime_min_heap = 90 * 1024;
  h.lifetime_max_loop = 21;
  h.voltage_dip_mv = 12;
  h.uptime_sec = 45;
  h.framing_errors = 1;
  h.parity_errors = 2;
  h.fifo_overflows = 3;
  h.break_detects = 4;

  char buf[256];
  BootBanner::format_compact_health(h, buf, sizeof(buf));
  CHECK_EQ(std::string(buf),
           "[SYS-HEALTH] up=45s | heap=100.0KB(min:90.0K) | maxblk=50.0K | loop=7ms(max:21ms) | "
           "rail=3.30V(dip:+12dmV) | wifi=-60dBm | uart_err=10");
}

TEST_CASE(test_banner_shows_firmware_change_and_other_slot_lines) {
  BannerFixture f;

  // Defaults: nothing changed; the bare snapshot type is "not inspected" (never the case on the device after setup(),
  // see test_banner_shows_the_slot_inspected_in_setup)
  std::string out = tcp_dump(f);
  CHECK(contains(out, " Active Boot Slot : ota_0\r\n Firmware Change  : none\r\n Other Slot       : ? inspection pending (headers only)\r\n"));

  // A detected update and an inspected other slot
  PlatformSnapshot snap = f.snap();
  FirmwareIdentity before = make_firmware_identity("hisense", "0.1.0-alpha.5", "abc1234", 0, "cab92a4b00000000");
  snap.history.last_change = classify_firmware_change(
      nullptr, make_firmware_identity("hisense", "0.1.0-alpha.6", "c71e371", 0, "50b7150d00000000"), &before, false, false);
  SlotInspectionResult other;
  other.inactive_slot = "ota_1";
  other.is_safe_to_boot = true;
  other.found_brand = "mitsubishi";
  other.desc_version = "0.1.0-alpha.6";
  other.desc_commit = "c71e371";
  other.short_sha = "50b7150d00000000";
  snap.history.other_slot = other_slot_info_from_inspection(other, "ota_0");

  DiagServer diag;
  openhvac_test::clear_diag_capture();
  BootBanner::dump(snap, &diag);
  out = openhvac_test::get_diag_sent_text();
  CHECK(contains(out, " Firmware Change  : update from hisense 0.1.0-alpha.5 (abc1234) [cab92a4b]\r\n"));
  CHECK(contains(out, " Other Slot       : ota_1 bootable mitsubishi 0.1.0-alpha.6 (c71e371) [50b7150d] (headers only)\r\n"));
  // The jig token is untouched
  CHECK(contains(out, "[OPENHVAC:BOOT] mac=AA:BB:CC:DD:EE:FF rev=1.0"));

  // First install
  snap.history.last_change = FirmwareChange{};
  snap.history.last_change.kind = FirmwareChangeKind::FIRST_INSTALL;
  openhvac_test::clear_diag_capture();
  BootBanner::dump(snap, &diag);
  CHECK(contains(openhvac_test::get_diag_sent_text(), " Firmware Change  : first install\r\n"));
}

// WP-ID-1a: setup() inspects the other slot (OtaSlotManager::inspect_inactive_slot, headers only) before the banner, so the
// snapshot the core hands to the banner carries the real slot and the banner never prints "inspection pending".
static SlotInspectionResult inspector_for_banner() {
  SlotInspectionResult r;
  r.inactive_slot = "ota_1";
  r.is_safe_to_boot = true;
  r.found_brand = "mitsubishi";
  r.desc_version = "0.1.0-alpha.6";
  r.desc_commit = "c71e371";
  r.short_sha = "50b7150d00000000";
  return r;
}

TEST_CASE(test_banner_shows_the_slot_inspected_in_setup) {
  BannerFixture f;
  OtaSlotManager ota;
  ota.set_slot_inspector(&inspector_for_banner);

  // Before setup() has inspected: pending (only possible before the banner)
  CHECK(ota.get_other_slot_info().status == OtherSlotStatus::PENDING);

  // What OpenHVACCore::inspect_other_slot() does before the banner, and what snapshot() then reads
  ota.inspect_inactive_slot();
  PlatformSnapshot snap = f.snap();
  snap.history.other_slot = ota.get_other_slot_info();
  CHECK(snap.history.other_slot.status == OtherSlotStatus::BOOTABLE);

  DiagServer diag;
  openhvac_test::clear_diag_capture();
  BootBanner::dump(snap, &diag);
  const std::string out = openhvac_test::get_diag_sent_text();
  CHECK(contains(out, " Other Slot       : ota_1 bootable mitsubishi 0.1.0-alpha.6 (c71e371) [50b7150d] (headers only)\r\n"));
  CHECK_FALSE(contains(out, "inspection pending"));
}

// WP-OTA-2 (4c): values that are measured after the first banner print read "pending", never a misleading 0.
TEST_CASE(test_banner_prints_pending_for_values_not_measured_yet) {
  BannerFixture f;
  PlatformSnapshot snap = f.snap();
  snap.lifecycle.wifi_assoc_ms = 0;
  snap.lifecycle.initial_rssi = 0;
  snap.power.post_rf_mv = 0;
  snap.bus.hvac_online = false;
  snap.bus.latency_ms = 0;

  DiagServer diag;
  openhvac_test::clear_diag_capture();
  BootBanner::dump(snap, &diag);
  const std::string out = openhvac_test::get_diag_sent_text();
  CHECK(contains(out, " Network Link     : Associated in pending | Initial RSSI: pending\r\n"));
  CHECK(contains(out, "Post-RF: pending (Dip: pending)\r\n"));
  CHECK(contains(out, " HVAC Bus Comms   : WAITING / TIMEOUT (response pending)\r\n"));
  CHECK_FALSE(contains(out, "Initial RSSI: 0 dBm"));
  CHECK_FALSE(contains(out, "Post-RF: 0 mV"));
  CHECK_FALSE(contains(out, "(0 ms response)"));
  // The jig token is byte-identical to the one printed with real values
  CHECK(contains(out, "[OPENHVAC:BOOT] mac=AA:BB:CC:DD:EE:FF rev=1.0"));

  // Once measured, the real numbers come back
  snap.lifecycle.wifi_assoc_ms = 900;
  snap.lifecycle.initial_rssi = -48;
  snap.power.post_rf_mv = 3250;
  snap.power.max_dip_mv = 56;
  snap.bus.hvac_online = true;
  snap.bus.latency_ms = 310;
  openhvac_test::clear_diag_capture();
  BootBanner::dump(snap, &diag);
  const std::string later = openhvac_test::get_diag_sent_text();
  CHECK(contains(later, " Network Link     : Associated in 900 ms | Initial RSSI: -48 dBm\r\n"));
  CHECK(contains(later, "Post-RF: 3250 mV (Dip: 56 mV)\r\n"));
  CHECK(contains(later, " HVAC Bus Comms   : ONLINE (Active) (310 ms response)\r\n"));
}

// WP-OTA-2 (4b): a window without a connected sample shows n/a; disconnected samples never reach Min / Avg.
TEST_CASE(test_health_box_wifi_line_excludes_disconnected_samples) {
  SystemHealthSampler sampler;
  sampler.record_sample(100000, 50000, SystemHealthSampler::RSSI_NOT_CONNECTED);
  sampler.record_sample(100000, 50000, -50);
  sampler.record_sample(100000, 50000, SystemHealthSampler::RSSI_NOT_CONNECTED);
  sampler.record_sample(100000, 50000, -60);
  SystemHealthTelemetry mixed{};
  sampler.commit_windows(mixed);
  CHECK_EQ(mixed.rssi.count, 2u);
  CHECK_EQ(mixed.rssi.min, -60);
  CHECK_EQ(mixed.rssi.max, -50);

  DiagServer diag;
  openhvac_test::set_diag_client_connected(diag, true);
  openhvac_test::clear_diag_capture();
  BootBanner::dump_health_telemetry(mixed, &diag, false);
  std::string out = openhvac_test::get_diag_sent_text();
  CHECK(contains(out, "Min:   -60 | Max:   -50"));
  CHECK_FALSE(contains(out, "-127"));

  sampler.record_sample(100000, 50000, SystemHealthSampler::RSSI_NOT_CONNECTED);
  SystemHealthTelemetry none{};
  sampler.commit_windows(none);
  CHECK(none.rssi.empty());
  openhvac_test::clear_diag_capture();
  BootBanner::dump_health_telemetry(none, &diag, false);
  out = openhvac_test::get_diag_sent_text();
  CHECK(contains(out, "Wi-Fi    : n/a (not connected in this window)"));
  CHECK_FALSE(contains(out, "-127"));
}

// WP-SETUP-1 (D9): the health box shows the NVS usage of the default partition, right after the heap lines.
TEST_CASE(test_health_box_shows_nvs_usage_or_na) {
  DiagServer diag;
  openhvac_test::set_diag_client_connected(diag, true);

  SystemHealthTelemetry with_nvs{};
  with_nvs.nvs.valid = true;
  with_nvs.nvs.used = 38;
  with_nvs.nvs.free = 466;
  with_nvs.nvs.total = 504;
  with_nvs.nvs.namespaces = 4;
  openhvac_test::clear_diag_capture();
  BootBanner::dump_health_telemetry(with_nvs, &diag, false);
  std::string out = openhvac_test::get_diag_sent_text();
  CHECK(contains(out, "NVS      :    38 / 504 entries (7 %) | Free: 466 | Namespaces: 4"));
  // placed after Frag and before Rail
  CHECK(out.find("Frag     :") < out.find("NVS      :"));
  CHECK(out.find("NVS      :") < out.find("Rail     :"));

  SystemHealthTelemetry unreadable{};  // nvs.valid defaults to false (read failed / host build)
  openhvac_test::clear_diag_capture();
  BootBanner::dump_health_telemetry(unreadable, &diag, false);
  out = openhvac_test::get_diag_sent_text();
  CHECK(contains(out, "NVS      : n/a"));

  SystemHealthTelemetry zero_total{};  // a bogus zero total must not divide by zero
  zero_total.nvs.valid = true;
  openhvac_test::clear_diag_capture();
  BootBanner::dump_health_telemetry(zero_total, &diag, false);
  CHECK(contains(openhvac_test::get_diag_sent_text(), "NVS      : n/a"));
}

// WP-OTA-2 (4a): connected -> "PASS (connected)" only; the scan evidence is for the not-connected case.
TEST_CASE(test_scorecard_gate5_connected_shows_no_scan_evidence) {
  BootQualificationMetrics m{};
  m.uptime_ms = ota_constants::PROBATION_MS;
  m.ota_component_ready = true;
  m.wifi_component_ready = true;
  m.max_loop_delta_ms = 10;
  m.min_free_dram = ota_constants::MIN_FREE_DRAM + 1024;
  m.largest_free_block = ota_constants::MIN_LARGEST_BLOCK + 1024;
  m.stack_headroom_bytes = ota_constants::MIN_STACK_HEADROOM + 512;
  m.wifi_evidence.ap_count = 3;
  m.wifi_evidence.own_ssid_seen = true;

  std::string out = capture_stdout([&]() {
    BootQualifier::log_scorecard(m, QualificationFailureReason::NONE, "ota_1");
  });
  CHECK(contains(out, "[Gate 5] Wi-Fi Link        : PASS (connected)"));
  CHECK_FALSE(contains(out, "APs seen"));
  CHECK_FALSE(contains(out, "own SSID seen"));
  CHECK_FALSE(contains(out, "last reason"));
  CHECK(BootQualifier::consume_scorecard_printed());
  CHECK_FALSE(BootQualifier::consume_scorecard_printed());  // consumed exactly once

  m.wifi_component_ready = false;
  out = capture_stdout([&]() {
    BootQualifier::log_scorecard(m, QualificationFailureReason::WIFI_COMPONENT_FAILED, "ota_1");
  });
  CHECK(contains(out, "APs seen: 3, own SSID seen: yes, last reason: 0"));
  BootQualifier::consume_scorecard_printed();
}

// Restart diagnostics: Reset Reason gains the raw ROM codes, one compact Previous Boot line every boot, extra lines only when abnormal.
TEST_CASE(test_banner_reset_reason_gains_rom_codes_and_previous_boot_line) {
  BannerFixture f;

  // Cold power-on, no ROM codes known (host default): the old text, a compact Previous Boot line, no extra block
  openhvac_test::set_millis(0);
  restart_diag::testing_reset();
  std::string out = tcp_dump(f);
  CHECK(contains(out, "[OPENHVAC:BOOT] mac=AA:BB:CC:DD:EE:FF"));  // jig token untouched
  CHECK_FALSE(contains(out, "(rst 0x"));
  CHECK(contains(out, " Previous Boot    : ended=power cause=- stage=- last_up_ms=-\r\n"));
  CHECK_FALSE(contains(out, "Prev Callers"));

  // A requested restart: compact line only
  restart_diag::begin_boot_with(ESP_RST_POWERON, 0x01, 0x01);
  restart_diag::set_stage(restart_diag::Stage::STABLE_30S);
  restart_diag::note_requested(restart_diag::Cause::SLOT_SWAP);
  restart_diag::begin_boot_with(ESP_RST_SW, 0x0C, 0x0C);
  out = tcp_dump(f);
  CHECK(contains(out, "(rst 0xc, cpu0=SW_CPU cpu1=SW_CPU)\r\n"));
  CHECK(contains(out, " Previous Boot    : ended=requested cause=slot_swap stage=stable_30s last_up_ms=0\r\n"));
  CHECK_FALSE(contains(out, "Prev Callers"));
  CHECK_FALSE(contains(out, "Prev Verdict"));

  // An unnamed esp_restart(): the extended block with the caller PCs
  const uint32_t pcs[2] = {0x400D1234u, 0x400D5678u};
  restart_diag::set_stage(restart_diag::Stage::BANNER_STARTED);
  restart_diag::testing_handler_with(pcs, 2);
  restart_diag::begin_boot_with(ESP_RST_SW, 0x0C, 0x0C);
  out = tcp_dump(f);
  CHECK(contains(out, " Previous Boot    : ended=unnamed_restart cause=esp_restart_unnamed stage=banner_started last_up_ms=0\r\n"));
  CHECK(contains(out, "Prev Reset Codes"));
  CHECK(contains(out, "ended by rst 0xc (cpu0=SW_CPU cpu1=SW_CPU) | began with rst 0xc (cpu0=SW_CPU cpu1=SW_CPU)"));
  CHECK(contains(out, "Prev Callers"));
  CHECK(contains(out, "0x400d1234 0x400d5678 (caller of esp_restart first"));
  CHECK(contains(out, "Prev Verdict"));

  // Unexplained: block without PCs
  restart_diag::begin_boot_with(ESP_RST_SW, 0x0C, 0x0C);
  out = tcp_dump(f);
  CHECK(contains(out, " Previous Boot    : ended=unexplained cause=none stage=boot_rom last_up_ms=0\r\n"));
  CHECK(contains(out, "none recorded (no esp_restart() was seen)"));

  restart_diag::testing_reset();  // leave the process-wide snapshot as a cold boot for the other tests
}

namespace {

// A board whose factory_data states these flags.
std::string dump_with_flags(uint32_t flags) {
  BannerFixture f;
  IdentityInputs in;
  in.factory_valid = true;
  in.factory = test_make_factory_block(1, 0, false);
  in.factory.body.hw_flags = flags;
  test_seal_factory_block(in.factory);
  f.identity.resolve(in);
  return tcp_dump(f);
}

// Everything between the Silicon Identity row and the Signature row.
std::string flag_rows(const std::string &out) {
  const size_t identity = out.find(" Silicon Identity : ");
  const size_t start = out.find("\r\n", identity) + 2;
  return out.substr(start, out.find(" Signature        : ") - start);
}

}  // namespace

TEST_CASE(test_banner_lists_the_hardware_flags_one_per_row_in_bit_order) {
  CHECK_EQ(flag_rows(dump_with_flags(0)), " Hardware Flags   : 0x00 (none)\r\n");
  CHECK_EQ(flag_rows(dump_with_flags(0x08)), " Hardware Flags   : 0x08\r\n   - External antenna\r\n");
  CHECK_EQ(flag_rows(dump_with_flags(0x0A)),
           " Hardware Flags   : 0x0A\r\n   - RS485 transceiver\r\n   - External antenna\r\n");
  CHECK_EQ(flag_rows(dump_with_flags(0x04)), " Hardware Flags   : 0x04\r\n   - Unknown flag (bit 2)\r\n");
  CHECK_EQ(flag_rows(dump_with_flags(0x80)), " Hardware Flags   : 0x80\r\n   - Unknown flag (bit 7)\r\n");
  // Bits 8-31 are information only: not listed
  CHECK_EQ(flag_rows(dump_with_flags(0x100)), " Hardware Flags   : 0x00 (none)\r\n");
}

TEST_CASE(test_banner_lists_all_eight_flag_bits_without_truncation) {
  const std::string out = dump_with_flags(0xFF);
  CHECK_EQ(flag_rows(out),
           " Hardware Flags   : 0xFF\r\n"
           "   - Unknown flag (bit 0)\r\n"
           "   - RS485 transceiver\r\n"
           "   - Unknown flag (bit 2)\r\n"
           "   - External antenna\r\n"
           "   - Unknown flag (bit 4)\r\n"
           "   - Unknown flag (bit 5)\r\n"
           "   - Unknown flag (bit 6)\r\n"
           "   - Unknown flag (bit 7)\r\n");
  CHECK(contains(out, " hw=0xFF model=OH\r\n\r\n"));
  CHECK(contains(out, " Factory Diag Port: TX=GPIO1 | RX=GPIO3 (115200 baud)\r\n"));
}

TEST_CASE(test_banner_flag_rows_carry_the_log_tag_on_the_console) {
  BannerFixture f;
  IdentityInputs in;
  in.factory_valid = true;
  in.factory = test_make_factory_block(1, 0, false);
  in.factory.body.hw_flags = 0x08;
  test_seal_factory_block(in.factory);
  f.identity.resolve(in);
  const std::string out = capture_stdout([&]() { BootBanner::dump(f.snap(), nullptr); });
  CHECK(contains(out, "[I][openhvac.banner]: Hardware Flags   : 0x08\r\n"
                      "[I][openhvac.banner]:   - External antenna\r\n"));
}

TEST_CASE(test_banner_has_no_flag_rows_on_an_unprovisioned_board) {
  BannerFixture f;
  f.identity.resolve(IdentityInputs{});
  CHECK_FALSE(contains(tcp_dump(f), "Hardware Flags"));
}
