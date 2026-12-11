#include "framework/test_framework.h"
#include "../../components/openhvac_fault_climate/fault_schedule.h"

using namespace esphome::openhvac_fault_climate;

TEST_CASE(fault_schedule_early_hang_starts_at_five_seconds) {
  CHECK_FALSE(schedule::loop_should_hang(FaultMode::HANG_EARLY, 4999));
  CHECK(schedule::loop_should_hang(FaultMode::HANG_EARLY, 5000));
}

TEST_CASE(fault_schedule_late_hang_is_later_than_the_30_second_counter_window) {
  CHECK_FALSE(schedule::loop_should_hang(FaultMode::HANG_LATE, 179999));
  CHECK(schedule::loop_should_hang(FaultMode::HANG_LATE, 180000));
}

TEST_CASE(fault_schedule_periodic_hang_is_later_than_the_300_second_clearing_window) {
  CHECK_FALSE(schedule::loop_should_hang(FaultMode::HANG_PERIODIC, 300000));
  CHECK(schedule::loop_should_hang(FaultMode::HANG_PERIODIC, 600000));
}

TEST_CASE(fault_schedule_timer_mode_hangs_only_in_the_timer) {
  CHECK_FALSE(schedule::loop_should_hang(FaultMode::HANG_TIMER, 100000));
  CHECK_FALSE(schedule::timer_should_hang(FaultMode::HANG_TIMER, 4999));
  CHECK(schedule::timer_should_hang(FaultMode::HANG_TIMER, 5000));
  CHECK_FALSE(schedule::timer_should_hang(FaultMode::HANG_EARLY, 100000));
}

TEST_CASE(fault_schedule_control_probe_never_hangs) {
  CHECK_FALSE(schedule::loop_should_hang(FaultMode::CONTROL_PROBE, 0xFFFFFFFFu));
  CHECK_FALSE(schedule::timer_should_hang(FaultMode::CONTROL_PROBE, 0xFFFFFFFFu));
}
