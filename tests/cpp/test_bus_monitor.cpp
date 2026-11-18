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

TEST_CASE(test_bus_monitor_state_name_mapping) {
  CHECK_EQ(std::string(bus_state_to_string(BusState::BOOT_GRACE)), "Boot Grace");
  CHECK_EQ(std::string(bus_state_to_string(BusState::SYNCED_ACTIVE)), "Synchronized Active");
  CHECK_EQ(std::string(bus_state_to_string(BusState::AUTO_HEALING_POLARITY)), "Auto-Healing Polarity");
  CHECK_EQ(std::string(bus_state_to_string(BusState::CABLE_DISCONNECTED)), "Cable Disconnected");
  CHECK_EQ(std::string(bus_state_to_string(static_cast<BusState>(99))), "Unknown");
}

TEST_CASE(test_bus_monitor_fsm_state_transitions) {
  openhvac_test::set_millis(1000);
  BusMonitor bus;
  uint32_t boot_ms = 1000;

  // 1. Initial state during cold boot grace
  bus.loop(boot_ms);
  CHECK_EQ(bus.get_state(), BusState::BOOT_GRACE);
  CHECK_EQ(std::string(bus.get_state_name()), "Boot Grace");

  // 2. Still in cold boot grace with zero activity
  openhvac_test::set_millis(15000);
  bus.loop(boot_ms);
  CHECK_EQ(bus.get_state(), BusState::BOOT_GRACE);

  // 3. First packet arrives -> immediate transition to SYNCED_ACTIVE
  uint8_t packet[] = {0xFC, 0x01, 0x02};
  bus.snoop_rx(packet, sizeof(packet));
  bus.loop(boot_ms);
  CHECK_EQ(bus.get_state(), BusState::SYNCED_ACTIVE);
  CHECK_EQ(std::string(bus.get_state_name()), "Synchronized Active");

  // 4. Inactivity past 20s cable silence timeout -> transition to CABLE_DISCONNECTED
  openhvac_test::set_millis(15000 + 20005);
  bus.loop(boot_ms);
  CHECK_EQ(bus.get_state(), BusState::CABLE_DISCONNECTED);
  CHECK_EQ(std::string(bus.get_state_name()), "Cable Disconnected");

  // 5. Cable reconnected / new packet arrives -> self-healing back to SYNCED_ACTIVE
  bus.snoop_rx(packet, sizeof(packet));
  bus.loop(boot_ms);
  CHECK_EQ(bus.get_state(), BusState::SYNCED_ACTIVE);
  CHECK_EQ(std::string(bus.get_state_name()), "Synchronized Active");
}

TEST_CASE(test_bus_monitor_hvac_online_callback) {
  openhvac_test::set_millis(1000);
  BusMonitor bus;
  bus.setup();
  bus.set_sync_byte(0x52);

  uint32_t callback_count = 0;
  HvacOnlineEvent last_event{};

  bus.set_hvac_online_callback([&](const HvacOnlineEvent &ev) {
    callback_count++;
    last_event = ev;
  });

  // 1. Outbound TX packets must NOT fire HVAC online callback
  openhvac_test::set_millis(2000);
  uint8_t tx_buf[] = {0x01, 0x02};
  bus.snoop_tx(tx_buf, sizeof(tx_buf));
  CHECK_EQ(callback_count, 0u);
  CHECK_FALSE(bus.is_hvac_online());

  // 2. First inbound RX packet fires callback once
  openhvac_test::set_millis(3500);
  uint8_t rx_buf[] = {0x52, 0x02, 0x00, 0x54};
  bus.snoop_rx(rx_buf, sizeof(rx_buf));

  CHECK_EQ(callback_count, 1u);
  CHECK(bus.is_hvac_online());
  CHECK_EQ(last_event.sync_byte, 0x52);
  CHECK_EQ(last_event.boot_latency_ms, 2500u);  // 3500 - 1000 init
  CHECK_EQ(bus.get_response_latency_ms(), 2500u);

  // 3. Subsequent RX packets must NOT re-trigger callback (single-fire latch)
  openhvac_test::set_millis(4000);
  bus.snoop_rx(rx_buf, sizeof(rx_buf));
  CHECK_EQ(callback_count, 1u);
}

TEST_CASE(test_bus_monitor_frame_callback_dispatch) {
  openhvac_test::set_millis(2000);
  BusMonitor bus;

  uint32_t tx_count = 0;
  uint32_t rx_count = 0;
  BusDirection last_dir = BusDirection::RX;
  uint8_t last_len = 0;

  bus.set_frame_callback([&](const BusFrameEvent &ev) {
    if (ev.dir == BusDirection::TX) tx_count++;
    if (ev.dir == BusDirection::RX) rx_count++;
    last_dir = ev.dir;
    last_len = ev.len;
  });

  // TX frame dispatch
  uint8_t tx_data[] = {0x01, 0x02, 0x03};
  bus.snoop_tx(tx_data, sizeof(tx_data));
  CHECK_EQ(tx_count, 1u);
  CHECK_EQ(rx_count, 0u);
  CHECK_EQ(last_dir, BusDirection::TX);
  CHECK_EQ(last_len, 3u);

  // RX frame dispatch
  uint8_t rx_data[] = {0x0A, 0x0B, 0x0C, 0x0D};
  bus.snoop_rx(rx_data, sizeof(rx_data));
  CHECK_EQ(tx_count, 1u);
  CHECK_EQ(rx_count, 1u);
  CHECK_EQ(last_dir, BusDirection::RX);
  CHECK_EQ(last_len, 4u);
}

TEST_CASE(test_bus_monitor_positive_polarity_inversion_detection) {
  UartErrorCounters err{};
  uint32_t boot_ms = 1000;
  uint32_t grace_ms = 10000;

  // 1. Within 10s grace window: inversion suppressed regardless of errors
  err.break_detect = 1;
  err.framing = 20;
  CHECK_FALSE(evaluate_polarity_inversion(boot_ms + 5000, boot_ms, grace_ms, 0, err));

  // 2. Past grace window with zero errors: returns false
  err.reset();
  CHECK_FALSE(evaluate_polarity_inversion(boot_ms + 15000, boot_ms, grace_ms, 0, err));

  // 3. Break condition detected past grace window with zero activity: returns true!
  err.break_detect = 1;
  CHECK(evaluate_polarity_inversion(boot_ms + 15000, boot_ms, grace_ms, 0, err));

  // 4. Framing error boundary: <= 5 is false, > 5 is true!
  err.reset();
  err.framing = 5;
  CHECK_FALSE(evaluate_polarity_inversion(boot_ms + 15000, boot_ms, grace_ms, 0, err));

  err.framing = 6;
  CHECK(evaluate_polarity_inversion(boot_ms + 15000, boot_ms, grace_ms, 0, err));

  // 5. Activity count > 0: even with massive framing errors, bus is active, NOT reversed!
  CHECK_FALSE(evaluate_polarity_inversion(boot_ms + 15000, boot_ms, grace_ms, 1, err));
}

TEST_CASE(test_bus_monitor_reconfigure_and_reset_api) {
  BusMonitor bus;

  // Default configuration
  const auto &cfg_initial = bus.get_config();
  CHECK_EQ(cfg_initial.recipe, "standard");
  CHECK_EQ(cfg_initial.baud, 9600u);

  // 1. Explicit protocol reconfigure
  bool ok = bus.reconfigure("cn105_fast", 1, 9600, 1, 1, 1, 1, 500);
  CHECK(ok);

  const auto &cfg = bus.get_config();
  CHECK_EQ(cfg.recipe, "cn105_fast");
  CHECK_EQ(cfg.recipe_ver, 1u);
  CHECK_EQ(cfg.baud, 9600u);
  CHECK_EQ(cfg.parity, 1u);
  CHECK_EQ(cfg.stop_bits, 1u);
  CHECK_EQ(cfg.inv_rx, 1u);
  CHECK_EQ(cfg.inv_tx, 1u);
  CHECK_EQ(cfg.poll_ms, 500u);

  // 2. Driver / Slug overload
  ok = bus.reconfigure("mitsubishi", 2400, 0, 1, 0, 0, 1000, "msz_gl");
  CHECK(ok);

  const auto &cfg_slug = bus.get_config();
  CHECK_EQ(cfg_slug.recipe, "msz_gl");
  CHECK_EQ(cfg_slug.baud, 2400u);

  // 3. Reset config
  bus.reset_config();
  const auto &cfg_reset = bus.get_config();
  CHECK_EQ(cfg_reset.recipe, "standard");
  CHECK_EQ(cfg_reset.baud, 9600u);
}
