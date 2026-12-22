#include "framework/test_framework.h"
#include "modules/utils/timer_math.h"
#include "modules/utils/uptime.h"
#include "modules/utils/system_health.h"
#include "modules/events/egress_debouncer.h"
#include "modules/hvac/bus_monitor.h"
#include "modules/lifecycle/system_lifecycle.h"
#include "modules/lifecycle/system_rtc_store.h"
#include "test_helpers.h"
#include "esphome/core/hal.h"

using namespace esphome::openhvac_core;

namespace {
constexpr uint32_t BEFORE_WRAP = 0xFFFFFF00u;  // 256 ms before millis() restarts at 0
}

TEST_CASE(timer_math_elapsed_across_the_wrap) {
  CHECK_EQ(elapsed_ms(100u, BEFORE_WRAP), 356u);
  CHECK_EQ(elapsed_ms(5u, 5u), 0u);
  CHECK_FALSE(has_elapsed(100u, BEFORE_WRAP, 357u));
  CHECK(has_elapsed(100u, BEFORE_WRAP, 356u));  // equality counts
  CHECK(has_elapsed(5u, 5u, 0u));
}

TEST_CASE(timer_math_deadline_across_the_wrap) {
  // Deadline after the wrap, now still before it
  CHECK_FALSE(deadline_reached(BEFORE_WRAP, 100u));
  CHECK_FALSE(deadline_reached(99u, 100u));
  CHECK(deadline_reached(100u, 100u));
  CHECK(deadline_reached(101u, 100u));
  // Deadline before the wrap, now already past it
  CHECK(deadline_reached(100u, BEFORE_WRAP));
  CHECK_FALSE(deadline_reached(BEFORE_WRAP - 1u, BEFORE_WRAP));
}

TEST_CASE(timer_wrap_debouncer_keeps_its_cooldown) {
  EgressDebouncer<int> debouncer(1000);
  int sent = 0;
  auto emit = [&sent](const int &) { sent++; };
  CHECK(debouncer.update(1, BEFORE_WRAP, emit));
  CHECK_FALSE(debouncer.update(2, 100u, emit));  // 356 ms later: still cooling down
  CHECK_FALSE(debouncer.loop(700u, emit));
  CHECK(debouncer.loop(744u, emit));             // 1000 ms after the first
  CHECK_EQ(sent, 2);
}

TEST_CASE(timer_wrap_bus_latency) {
  openhvac_test::set_millis(BEFORE_WRAP);
  BusMonitor bus;
  bus.setup();
  bus.mark_tx_activity();
  openhvac_test::set_millis(100u);
  bus.mark_rx_activity();
  CHECK_EQ(bus.get_response_latency_ms(), 356u);
  openhvac_test::reset_millis();
}

TEST_CASE(timer_wrap_boot_grace_does_not_come_back) {
  openhvac_test::set_millis(1000u);
  BusMonitor bus;
  bus.setup();
  openhvac_test::set_millis(40000u);
  bus.loop(0);
  CHECK_EQ(bus.get_state(), BusState::CABLE_DISCONNECTED);
  openhvac_test::set_millis(2000u);  // wrapped: 1 s "after boot" again
  bus.loop(0);
  CHECK_EQ(bus.get_state(), BusState::CABLE_DISCONNECTED);
  CHECK(bus.is_bus_silent());
  openhvac_test::reset_millis();
}

TEST_CASE(timer_wrap_silent_bus_stays_silent) {
  openhvac_test::set_millis(1000u);
  BusMonitor bus;
  bus.setup();
  bus.mark_rx_activity();
  openhvac_test::set_millis(10000u);
  bus.loop(0);
  openhvac_test::set_millis(12000u);
  bus.loop(0);
  CHECK_EQ(bus.get_state(), BusState::CABLE_DISCONNECTED);
  openhvac_test::set_millis(1500u);  // 49.7 days after the last byte the elapsed time is small again
  bus.loop(0);
  CHECK_EQ(bus.get_state(), BusState::CABLE_DISCONNECTED);
  bus.mark_rx_activity();
  bus.loop(0);
  CHECK_EQ(bus.get_state(), BusState::SYNCED_ACTIVE);
  openhvac_test::reset_millis();
}

TEST_CASE(timer_wrap_open_trial_still_commits) {
  test::reset_test_rtc();
  RtcStateStore::arm_trial(0x00010000u);
  SystemLifecycle sys;
  sys.init();
  sys.poll_runtime(ota_constants::EXTENDED_PROBATION_MAX_MS, true, false);  // no Wi-Fi: stays on trial
  CHECK_FALSE(sys.is_boot_marked_stable());
  CHECK_EQ(sys.get_trial_remaining_s(sys.get_boot_time() + 100u), 0u);  // uptime wrapped
  sys.poll_runtime(100u, true, true);                                    // Wi-Fi arrives right after the wrap
  CHECK(sys.is_boot_marked_stable());
  test::reset_test_rtc();
}

TEST_CASE(reported_uptime_keeps_growing_past_the_millis_wrap) {
  test::reset_test_rtc();
  openhvac_test::set_millis(BEFORE_WRAP);
  SystemHealthSampler health;
  const uint32_t before = health.snapshot().uptime_s;
  CHECK_EQ(before, 4294967u);
  openhvac_test::advance_millis(10000u);
  CHECK_EQ(millis(), 9744u);  // the 32-bit clock restarted
  CHECK_EQ(uptime_seconds(), 4294977u);
  CHECK_EQ(health.snapshot().uptime_s, 4294977u);

  SystemLifecycle boot1;  // the uptime kept for the next boot ("Prev Uptime") does not restart either
  boot1.init(0x11112222u);
  boot1.poll_runtime(millis());
  SystemLifecycle boot2;
  boot2.init(0x11112222u);
  CHECK_EQ(SystemLifecycle::get_prev_uptime_sec(), 4294977u);
  openhvac_test::reset_millis();
  test::reset_test_rtc();
}
