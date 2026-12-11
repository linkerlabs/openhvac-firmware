// WP-OTA-2: board-test findings. Planned reboots are not unstable, the health box never shares a second with the
// probation scorecard, the sniffer joins the pieces of one bus frame, and the other slot is judged by its headers only.
#include "framework/test_framework.h"
#include "test_helpers.h"
#include "modules/lifecycle/firmware_history.h"
#include "modules/lifecycle/partition_inspector.h"
#include "modules/lifecycle/system_lifecycle.h"
#include "modules/telemetry/rx_frame_coalescer.h"
#include "modules/utils/health_pacer.h"
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

using namespace esphome::openhvac_core;

namespace {

struct EmittedFrame {
  uint32_t timestamp_ms;
  std::string direction;
  std::vector<uint8_t> data;
};

void collect_frame(void *context, uint32_t timestamp_ms, const char *direction, const uint8_t *data, size_t len) {
  static_cast<std::vector<EmittedFrame> *>(context)->push_back({timestamp_ms, direction, {data, data + len}});
}

// The 22-byte Mitsubishi frame of the board test (FC 62 01 30 10 ... checksum)
const uint8_t BOARD_FRAME[22] = {0xFC, 0x62, 0x01, 0x30, 0x10, 0x02, 0x00, 0x00, 0x01, 0x03, 0x08,
                                 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4F};

}  // namespace

// ---- 3. Planned reboots are not unstable -------------------------------------------------------------------------

TEST_CASE(test_is_unstable_reset_table) {
  struct Row {
    esp_reset_reason_t reason;
    bool unstable;
  };
  const Row rows[] = {
      {ESP_RST_PANIC, true},       {ESP_RST_INT_WDT, true},      {ESP_RST_TASK_WDT, true},
      {ESP_RST_WDT, true},         {ESP_RST_CPU_LOCKUP, true},   {ESP_RST_UNKNOWN, true},
      {ESP_RST_SW, false},         {ESP_RST_POWERON, false},     {ESP_RST_EXT, false},
      {ESP_RST_DEEPSLEEP, false},  {ESP_RST_BROWNOUT, false},    {ESP_RST_PWR_GLITCH, false},
      {ESP_RST_EFUSE, false},      {ESP_RST_SDIO, false},        {ESP_RST_USB, false},
      {ESP_RST_JTAG, false},
  };
  for (const Row &row : rows) {
    CHECK_EQ(is_unstable_reset(row.reason), row.unstable);
  }
}

TEST_CASE(test_planned_reboots_never_enter_safe_recovery) {
  test::reset_test_rtc();
  const uint32_t token = 0x5EED0001u;

  // First boot after flashing (power-on), then ten planned restarts in a row (HA restart button, App.safe_reboot(),
  // OTA reboot, slot swap): none of them is a crash.
  test::set_simulated_reset_reason(ESP_RST_POWERON);
  {
    SystemLifecycle boot;
    boot.init(token);
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 0u);
  }
  test::set_simulated_reset_reason(ESP_RST_SW);
  for (int i = 0; i < 10; i++) {
    SystemLifecycle boot;
    boot.init(token);
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 0u);
    CHECK_FALSE(boot.is_safe_recovery());
    CHECK_EQ(boot.get_state(), LifecycleState::COMMITTED_STABLE);
  }

  // A fresh image after an OTA (software reset) starts at 0 as well
  {
    SystemLifecycle boot;
    boot.init(0x5EED0002u);
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 0u);
  }

  // Crashes still count and still reach Safe Recovery at the threshold: the semantics of the failsafe are unchanged
  test::set_simulated_reset_reason(ESP_RST_PANIC);
  for (uint32_t expected = 1; expected <= 2; expected++) {
    SystemLifecycle boot;
    boot.init(0x5EED0002u);
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), expected);
    CHECK_FALSE(boot.is_safe_recovery());
  }
  {
    SystemLifecycle boot;
    boot.init(0x5EED0002u);
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 3u);
    CHECK(boot.is_safe_recovery());
    // Safe Recovery no longer clears itself (the HVAC library is disabled there); a requested restart forgives the count
    boot.poll_runtime(30000, true, true);
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 3u);
    CHECK(boot.is_safe_recovery());
    SystemLifecycle::rearm_hvac_library();
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 0u);
  }

  // A planned reboot in the middle of a crash streak does not add to it (and does not erase it either)
  test::set_simulated_reset_reason(ESP_RST_TASK_WDT);
  {
    SystemLifecycle boot;
    boot.init(0x5EED0002u);
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 1u);
  }
  test::set_simulated_reset_reason(ESP_RST_SW);
  {
    SystemLifecycle boot;
    boot.init(0x5EED0002u);
    CHECK_EQ(SystemLifecycle::get_unstable_reboot_count(), 1u);
  }

  test::reset_simulated_reset_reason();
  test::reset_test_rtc();
}

// ---- 2. Health box pacing (F-30) ---------------------------------------------------------------------------------

TEST_CASE(test_health_pacer_keeps_the_cadence_without_a_burst) {
  HealthPacer pacer(10000);
  CHECK_FALSE(pacer.due(9999));
  CHECK(pacer.due(10000));
  pacer.fired(10000);
  CHECK_FALSE(pacer.due(19999));
  CHECK(pacer.due(20000));
  pacer.fired(20000);
  CHECK(pacer.due(30000));  // no burst: exactly on the cadence
}

TEST_CASE(test_health_pacer_waits_for_the_console_to_drain_after_a_scorecard) {
  HealthPacer pacer(10000);
  pacer.fired(20000);
  // The probation verdict prints the scorecard at 30 s, in the same loop iteration the health box falls due
  pacer.note_console_burst(30000);
  CHECK_FALSE(pacer.due(30000));
  CHECK_FALSE(pacer.due(30000 + HealthPacer::CONSOLE_DRAIN_HOLDOFF_MS - 1));
  CHECK(pacer.due(30000 + HealthPacer::CONSOLE_DRAIN_HOLDOFF_MS));
  pacer.fired(31000);
  // Back on the normal cadence from the moment it printed
  CHECK_FALSE(pacer.due(40999));
  CHECK(pacer.due(41000));
}

TEST_CASE(test_health_pacer_burst_long_before_the_deadline_changes_nothing) {
  HealthPacer pacer(10000);
  pacer.fired(1000);
  pacer.note_console_burst(2000);  // e.g. the checkpoint at 15 s of an earlier window
  CHECK(pacer.due(11000));
  // Wrap-safe
  HealthPacer wrap(10000);
  wrap.fired(0xFFFFFFF0u);
  CHECK_FALSE(wrap.due(5u));
  CHECK(wrap.due(0xFFFFFFF0u + 10000u));
}

// ---- 4d. One bus frame is one sniffer line -----------------------------------------------------------------------

TEST_CASE(test_coalescer_joins_a_frame_split_by_a_loop_stall) {
  std::vector<EmittedFrame> out;
  RxFrameCoalescer c(&collect_frame, &out);
  // The board test: 19 B at +46.091 s, the remaining 3 B 2 ms later
  c.push(46091, "RX <-", BOARD_FRAME, 19);
  CHECK(out.empty());
  c.push(46093, "RX <-", BOARD_FRAME + 19, 3);
  CHECK(out.empty());
  c.tick(46093 + RxFrameCoalescer::IDLE_GAP_MS);  // still within the gap
  CHECK(out.empty());
  c.tick(46093 + RxFrameCoalescer::IDLE_GAP_MS + 1);
  CHECK_EQ(out.size(), 1u);
  CHECK_EQ(out[0].data.size(), 22u);
  CHECK_EQ(out[0].timestamp_ms, 46091u);  // the line carries the first chunk's time
  CHECK(std::equal(out[0].data.begin(), out[0].data.end(), BOARD_FRAME));
  CHECK_FALSE(c.has_pending());
}

TEST_CASE(test_coalescer_never_joins_across_a_direction_change_or_a_long_gap) {
  std::vector<EmittedFrame> out;
  RxFrameCoalescer c(&collect_frame, &out);
  const uint8_t tx[3] = {0xFC, 0x5A, 0x01};
  c.push(1000, "TX ->", tx, sizeof(tx));
  c.push(1002, "RX <-", BOARD_FRAME, 22);  // direction change ends the TX frame at once
  CHECK_EQ(out.size(), 1u);
  CHECK_EQ(out[0].direction, std::string("TX ->"));
  CHECK_EQ(out[0].data.size(), 3u);

  c.push(1200, "RX <-", BOARD_FRAME, 22);  // 198 ms later: a new frame, the previous one is emitted whole
  CHECK_EQ(out.size(), 2u);
  CHECK_EQ(out[1].direction, std::string("RX <-"));
  CHECK_EQ(out[1].data.size(), 22u);
  c.flush();
  CHECK_EQ(out.size(), 3u);
  c.flush();  // nothing pending: no empty line
  CHECK_EQ(out.size(), 3u);
}

TEST_CASE(test_coalescer_caps_a_frame_and_passes_oversized_chunks_through) {
  std::vector<EmittedFrame> out;
  RxFrameCoalescer c(&collect_frame, &out);
  std::vector<uint8_t> big(200, 0xAA);
  c.push(10, "RX <-", big.data(), big.size());
  c.push(11, "RX <-", big.data(), big.size());  // 400 B would exceed the cap: the first one is emitted first
  CHECK_EQ(out.size(), 1u);
  CHECK_EQ(out[0].data.size(), 200u);
  CHECK_EQ(c.pending_bytes(), 200u);

  std::vector<uint8_t> huge(300, 0xBB);
  c.push(12, "RX <-", huge.data(), huge.size());  // longer than any frame: straight through, nothing joined
  CHECK_EQ(out.size(), 3u);
  CHECK_EQ(out[2].data.size(), 300u);
  CHECK_FALSE(c.has_pending());
}

TEST_CASE(test_coalescer_is_wrap_safe_and_ignores_empty_chunks) {
  std::vector<EmittedFrame> out;
  RxFrameCoalescer c(&collect_frame, &out);
  c.push(5, "RX <-", nullptr, 4);
  c.push(5, "RX <-", BOARD_FRAME, 0);
  CHECK_FALSE(c.has_pending());
  c.push(0xFFFFFFFEu, "RX <-", BOARD_FRAME, 19);
  c.push(1u, "RX <-", BOARD_FRAME + 19, 3);  // the millisecond counter wrapped between the two pieces
  c.flush();
  CHECK_EQ(out.size(), 1u);
  CHECK_EQ(out[0].data.size(), 22u);
}

// ---- 1. The other slot is judged by its headers only -------------------------------------------------------------

TEST_CASE(test_other_slot_status_comes_from_the_headers_only) {
  // Headers valid and otadata not condemned: bootable (documented as "not a full verification")
  SlotInspectionResult ok;
  ok.inactive_slot = "ota_1";
  ok.is_safe_to_boot = true;
  ok.found_brand = "mitsubishi";
  CHECK(other_slot_info_from_inspection(ok, "ota_0").status == OtherSlotStatus::BOOTABLE);

  // Never written / erased (no app descriptor magic): empty, not an error
  SlotInspectionResult empty;
  empty.inactive_slot = "ota_1";
  empty.is_empty = true;
  empty.rejection_reason = "Empty / unwritten slot";
  CHECK(other_slot_info_from_inspection(empty, "ota_0").status == OtherSlotStatus::EMPTY);
  CHECK_EQ(resolve_inactive_slot_status(empty), "Empty / Unwritten");

  // otadata ABORTED / INVALID: condemned even though its headers are still readable
  SlotInspectionResult condemned;
  condemned.inactive_slot = "ota_1";
  condemned.is_condemned = true;
  condemned.found_brand = "mitsubishi";
  const OtherSlotInfo info = other_slot_info_from_inspection(condemned, "ota_0");
  CHECK(info.status == OtherSlotStatus::CONDEMNED);
  CHECK(info.has_image);  // the history still reports what the failed image was

  // No OpenHVAC descriptor: invalid
  SlotInspectionResult foreign;
  foreign.inactive_slot = "ota_1";
  foreign.reject_code = REJECT_CODE_NO_DESCRIPTOR;
  CHECK(other_slot_info_from_inspection(foreign, "ota_0").status == OtherSlotStatus::INVALID);

  // The host inspector has no flash: it must say so instead of claiming a slot is bootable
  const SlotInspectionResult host = PartitionInspector::inspect_inactive_slot();
  CHECK_FALSE(host.is_safe_to_boot);
}
