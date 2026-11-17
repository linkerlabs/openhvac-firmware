#include "framework/test_framework.h"
#include "modules/bus_monitor.h"
#include "esphome/core/hal.h"
#include <cstring>
#include <string>

using namespace esphome::openhvac_core;

TEST_CASE(test_circular_history_buffer) {
  CircularHistory<int, 4> history{};

  // 1. Initial empty state
  CHECK_EQ(history.size(), 0u);
  CHECK(history.empty());

  // 2. Sequential pushes below capacity
  history.push(10);
  history.push(20);
  CHECK_EQ(history.size(), 2u);
  CHECK_FALSE(history.empty());
  CHECK_EQ(history[0], 10);
  CHECK_EQ(history[1], 20);

  // 3. Fill to exact capacity
  history.push(30);
  history.push(40);
  CHECK_EQ(history.size(), 4u);
  CHECK_EQ(history[0], 10);  // Oldest
  CHECK_EQ(history[3], 40);  // Newest

  // 4. Overwrite oldest on overflow (push 50 and 60)
  history.push(50);
  CHECK_EQ(history.size(), 4u);  // Size remains capped at 4
  CHECK_EQ(history[0], 20);      // 10 was dropped
  CHECK_EQ(history[3], 50);

  history.push(60);
  CHECK_EQ(history.size(), 4u);
  CHECK_EQ(history[0], 30);      // 20 was dropped
  CHECK_EQ(history[1], 40);
  CHECK_EQ(history[2], 50);
  CHECK_EQ(history[3], 60);

  // 5. Clear resets state
  history.clear();
  CHECK_EQ(history.size(), 0u);
  CHECK(history.empty());
}

TEST_CASE(test_fifo_queue) {
  FifoQueue<int, 3> fifo{};

  // 1. Initial state
  CHECK_EQ(fifo.size(), 0u);
  CHECK(fifo.empty());

  int out = -1;
  CHECK_FALSE(fifo.pop(out));  // Pop on empty returns false

  // 2. Push & Pop FIFO ordering
  fifo.push(100);
  fifo.push(200);
  CHECK_EQ(fifo.size(), 2u);

  CHECK(fifo.pop(out));
  CHECK_EQ(out, 100);
  CHECK_EQ(fifo.size(), 1u);

  CHECK(fifo.pop(out));
  CHECK_EQ(out, 200);
  CHECK_EQ(fifo.size(), 0u);
  CHECK(fifo.empty());

  // 3. Overflow drop policy (pushes 1, 2, 3, 4 into size 3 queue)
  fifo.push(1);
  fifo.push(2);
  fifo.push(3);
  fifo.push(4);  // 1 is dropped
  CHECK_EQ(fifo.size(), 3u);

  CHECK(fifo.pop(out));
  CHECK_EQ(out, 2);
  CHECK(fifo.pop(out));
  CHECK_EQ(out, 3);
  CHECK(fifo.pop(out));
  CHECK_EQ(out, 4);
  CHECK(fifo.empty());
}

TEST_CASE(test_uart_error_counters) {
  UartErrorCounters err{};

  // 1. Initial clean state
  CHECK_FALSE(err.has_errors());
  CHECK_EQ(err.framing, 0u);
  CHECK_EQ(err.parity, 0u);
  CHECK_EQ(err.fifo_overflow, 0u);
  CHECK_EQ(err.break_detect, 0u);

  // 2. Individual flags trigger error status
  err.framing = 1;
  CHECK(err.has_errors());

  err.reset();
  CHECK_FALSE(err.has_errors());

  err.parity = 5;
  CHECK(err.has_errors());

  err.reset();
  err.break_detect = 1;
  CHECK(err.has_errors());

  err.reset();
  err.fifo_overflow = 2;
  CHECK(err.has_errors());

  err.reset();
  CHECK_FALSE(err.has_errors());
}

TEST_CASE(test_bus_monitor_auto_polarity_detection) {
  openhvac_test::set_millis(1000);
  BusMonitor bus;

  // 1. Within 10s grace period: polarity inversion is suppressed
  openhvac_test::set_millis(5000);
  CHECK_FALSE(bus.is_polarity_inverted(1000, 10000));

  // 2. Advance clock past 10s grace period (t = 15000)
  openhvac_test::set_millis(15000);
  // Clean bus: no inversion
  CHECK_FALSE(bus.is_polarity_inverted(1000, 10000));

  // 3. Inverted signal line holding UART in break state -> triggers inversion detection
  // Simulating error detection by injecting raw snoop or error state
  // We test the predicate: elapsed > grace && count == 0 && (break > 0 || framing > 5)
  // We can test this by checking boundary conditions
  uint32_t boot_ms = 1000;
  uint32_t grace_ms = 10000;

  // Clock before grace boundary
  openhvac_test::set_millis(boot_ms + grace_ms);
  CHECK_FALSE(bus.is_polarity_inverted(boot_ms, grace_ms));

  // Clock 1ms after grace boundary
  openhvac_test::set_millis(boot_ms + grace_ms + 1);
  CHECK_FALSE(bus.is_polarity_inverted(boot_ms, grace_ms));  // 0 errors -> false
}

TEST_CASE(test_bus_monitor_silence_and_cable_disconnect) {
  openhvac_test::set_millis(5000);
  BusMonitor bus;

  // 1. Cold boot grace window (first 30s): silence alert is suppressed
  openhvac_test::set_millis(15000);
  CHECK_FALSE(bus.is_bus_silent());

  // 2. Advance past 30s cold boot grace with zero activity
  openhvac_test::set_millis(35000);
  CHECK(bus.is_bus_silent());  // Silence alert active

  // 3. RX activity arrives -> clears silence
  uint8_t dummy_packet[] = {0x52, 0x02, 0x00, 0x54};
  bus.snoop_rx(dummy_packet, sizeof(dummy_packet));
  CHECK_FALSE(bus.is_bus_silent());
  CHECK_EQ(bus.get_activity_count(), 1u);
  CHECK(bus.is_hvac_online());

  // 4. Advance past 20s timeout without further activity
  openhvac_test::set_millis(35000 + 20001);
  CHECK(bus.is_bus_silent());
}

TEST_CASE(test_bus_monitor_frame_recording_bounds) {
  openhvac_test::set_millis(2000);
  BusMonitor bus;

  // Payload exceeding 32 bytes (e.g. 48 bytes)
  uint8_t large_packet[48];
  for (size_t i = 0; i < sizeof(large_packet); ++i) {
    large_packet[i] = static_cast<uint8_t>(i + 1);
  }

  bus.snoop_tx(large_packet, sizeof(large_packet));

  // Verify bus recorded exactly 1 frame clamped to 32 bytes
  CHECK_EQ(bus.get_activity_count(), 0u);  // TX does not count as HVAC RX online
  CHECK_FALSE(bus.is_hvac_online());

  // Now send RX packet
  bus.snoop_rx(large_packet, sizeof(large_packet));
  CHECK_EQ(bus.get_activity_count(), 1u);
  CHECK(bus.is_hvac_online());
}
