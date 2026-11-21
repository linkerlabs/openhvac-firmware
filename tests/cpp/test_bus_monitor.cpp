#include "framework/test_framework.h"
#include "modules/hvac/bus_monitor.h"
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

TEST_CASE(test_bus_monitor_polarity_inversion_state) {
  BusMonitor bus;

  // 1. Clean default configuration: no inversion
  CHECK_FALSE(bus.is_polarity_inverted());

  // 2. Dynamic recipe reconfiguration with inverted lines
  bus.reconfigure("hisense_inv", 1, 9600, 0, 1, 1, 1, 1000);
  CHECK(bus.is_polarity_inverted());

  // 3. Reset defaults reverts to non-inverted
  bus.reset_config();
  CHECK_FALSE(bus.is_polarity_inverted());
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

  // 4. Advance past 5s timeout without further activity
  openhvac_test::set_millis(35000 + 5001);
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
  CHECK_EQ(std::string(bus_state_to_string(BusState::CABLE_DISCONNECTED)), "Cable Disconnected");
  CHECK_EQ(std::string(bus_state_to_string(BusState::POLARITY_INVERTED)), "Polarity Inverted");
  CHECK_EQ(std::string(bus_state_to_string(BusState::NOISY_OR_BAUD_FAULT)), "Baud or Noise Fault");
  CHECK_EQ(std::string(bus_state_to_string(BusState::PROTOCOL_MISMATCH)), "Protocol Mismatch");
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

  // 4. Inactivity past 5s cable silence timeout + 1s debounce window -> transition to CABLE_DISCONNECTED
  openhvac_test::set_millis(15000 + 5005);
  bus.loop(boot_ms);  // Fault detected, 1000ms debounce timer starts
  CHECK_EQ(bus.get_state(), BusState::SYNCED_ACTIVE);  // Still protected by debounce
  openhvac_test::set_millis(15000 + 5005 + 1005);
  bus.loop(boot_ms);  // Debounce window satisfied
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
  CHECK_EQ(bus.get_response_latency_ms(), 1500u);  // 3500 - 2000 tx latency

  // 3. Subsequent RX packets must NOT re-trigger callback (single-fire latch)
  openhvac_test::set_millis(4000);
  bus.snoop_rx(rx_buf, sizeof(rx_buf));
  CHECK_EQ(callback_count, 1u);
}

TEST_CASE(test_bus_monitor_link_callback_dispatch) {
  openhvac_test::set_millis(1000);
  BusMonitor bus;
  uint32_t boot_ms = 1000;

  std::vector<BusLinkEvent> link_events;
  bus.set_link_callback([&](const BusLinkEvent &ev) {
    link_events.push_back(ev);
  });

  // 1. In BOOT_GRACE, link callback must NOT fire
  bus.loop(boot_ms);
  CHECK_EQ(link_events.size(), 0u);

  // 2. Transition to SYNCED_ACTIVE on RX activity
  uint8_t packet[] = {0x01, 0x02};
  bus.snoop_rx(packet, sizeof(packet));
  CHECK_EQ(link_events.size(), 1u);
  if (!link_events.empty()) {
    CHECK(link_events[0].is_connected);
    CHECK_EQ(std::string(link_events[0].reason), "active");
    CHECK_EQ(std::string(link_events[0].bus_status), "synced");
  }

  // 3. Transition to CABLE_DISCONNECTED after silence + 1s debounce
  openhvac_test::set_millis(1000 + 5005);
  bus.loop(boot_ms);
  openhvac_test::set_millis(1000 + 5005 + 1005);
  bus.loop(boot_ms);
  CHECK_EQ(link_events.size(), 2u);
  if (link_events.size() >= 2) {
    CHECK_FALSE(link_events[1].is_connected);
    CHECK_EQ(std::string(link_events[1].reason), "bus_silent");
    CHECK_EQ(std::string(link_events[1].bus_status), "cable_disconnected");
  }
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

TEST_CASE(test_bus_monitor_fault_classification) {
  openhvac_test::set_millis(1000);
  BusMonitor bus;
  uint32_t boot_ms = 1000;

  // 1. Polarity inversion via active configuration
  bus.set_polarity(true, true);
  uint8_t packet[] = {0x01, 0x02};
  bus.snoop_rx(packet, sizeof(packet));
  bus.loop(boot_ms);  // Starts debounce
  openhvac_test::set_millis(3005);
  bus.loop(boot_ms);  // 2000ms debounce satisfied
  CHECK_EQ(bus.get_state(), BusState::POLARITY_INVERTED);
  CHECK_EQ(std::string(bus.get_state_name()), "Polarity Inverted");

  // 2. Protocol mismatch flag
  bus.reset_config();
  bus.snoop_rx(packet, sizeof(packet));
  bus.set_protocol_mismatch(true);
  bus.loop(boot_ms);  // Starts debounce
  openhvac_test::set_millis(5010);
  bus.loop(boot_ms);  // 2000ms debounce satisfied
  CHECK_EQ(bus.get_state(), BusState::PROTOCOL_MISMATCH);
  CHECK_EQ(std::string(bus.get_state_name()), "Protocol Mismatch");

  // 3. Recovery when protocol mismatch is cleared
  bus.set_protocol_mismatch(false);
  bus.loop(boot_ms);
  CHECK_EQ(bus.get_state(), BusState::SYNCED_ACTIVE);
}

TEST_CASE(test_bus_monitor_transaction_dropped_polls_timeout) {
  openhvac_test::set_millis(1000);
  BusMonitor bus;
  uint32_t boot_ms = 1000;

  std::vector<BusLinkEvent> link_events;
  bus.set_link_callback([&](const BusLinkEvent &ev) {
    link_events.push_back(ev);
  });

  // 1. Initial RX puts bus in SYNCED_ACTIVE
  uint8_t rx_pkt[] = {0x52, 0x02, 0x00, 0x54};
  bus.snoop_rx(rx_pkt, sizeof(rx_pkt));
  bus.loop(boot_ms);
  CHECK_EQ(bus.get_state(), BusState::SYNCED_ACTIVE);
  CHECK_EQ(bus.get_consecutive_dropped_polls(), 0u);
  CHECK_EQ(link_events.size(), 1u);
  CHECK(link_events[0].is_connected);
  CHECK_EQ(std::string(link_events[0].reason), "active");

  // 2. Poll 1 sent over TX -> in flight
  openhvac_test::set_millis(2000);
  uint8_t tx_pkt[] = {0x01, 0x03, 0x00, 0x04};
  bus.snoop_tx(tx_pkt, sizeof(tx_pkt));
  CHECK_EQ(bus.get_consecutive_dropped_polls(), 0u);

  // Advance time past 1000ms transaction timeout without RX reply -> dropped poll 1
  openhvac_test::set_millis(3005);
  bus.loop(boot_ms);
  CHECK_EQ(bus.get_consecutive_dropped_polls(), 1u);
  CHECK_EQ(bus.get_state(), BusState::SYNCED_ACTIVE);  // Not yet at threshold 3

  // 3. Poll 2 sent over TX -> advance past timeout -> dropped poll 2
  openhvac_test::set_millis(4000);
  bus.snoop_tx(tx_pkt, sizeof(tx_pkt));
  openhvac_test::set_millis(5005);
  bus.loop(boot_ms);
  CHECK_EQ(bus.get_consecutive_dropped_polls(), 2u);
  CHECK_EQ(bus.get_state(), BusState::SYNCED_ACTIVE);  // Still protected

  // 4. Poll 3 sent over TX -> advance past timeout -> dropped poll 3 (threshold reached!)
  openhvac_test::set_millis(6000);
  bus.snoop_tx(tx_pkt, sizeof(tx_pkt));
  openhvac_test::set_millis(7005);
  bus.loop(boot_ms);  // Reaches threshold 3, debounce starts
  CHECK_EQ(bus.get_consecutive_dropped_polls(), 3u);

  // Advance past 1000ms debounce
  openhvac_test::set_millis(7005 + 1005);
  bus.loop(boot_ms);
  CHECK_EQ(bus.get_state(), BusState::CABLE_DISCONNECTED);
  CHECK_EQ(std::string(bus.get_disconnect_reason()), "timeout");

  // Verify link event was dispatched with reason "timeout" and status "timeout"
  CHECK_EQ(link_events.size(), 2u);
  if (link_events.size() >= 2) {
    CHECK_FALSE(link_events[1].is_connected);
    CHECK_EQ(std::string(link_events[1].reason), "timeout");
    CHECK_EQ(std::string(link_events[1].bus_status), "timeout");
  }

  // 5. Indoor unit recovers: RX response arrives
  openhvac_test::set_millis(9000);
  bus.snoop_rx(rx_pkt, sizeof(rx_pkt));
  bus.loop(boot_ms);
  CHECK_EQ(bus.get_state(), BusState::SYNCED_ACTIVE);
  CHECK_EQ(bus.get_consecutive_dropped_polls(), 0u);
  CHECK_EQ(std::string(bus.get_disconnect_reason()), "active");

  CHECK_EQ(link_events.size(), 3u);
  if (link_events.size() >= 3) {
    CHECK(link_events[2].is_connected);
    CHECK_EQ(std::string(link_events[2].reason), "active");
    CHECK_EQ(std::string(link_events[2].bus_status), "synced");
  }
}

TEST_CASE(test_bus_monitor_transaction_latency_tracking) {
  openhvac_test::set_millis(1000);
  BusMonitor bus;

  // TX sent at t=2000
  openhvac_test::set_millis(2000);
  uint8_t tx_pkt[] = {0x01, 0x02};
  bus.snoop_tx(tx_pkt, sizeof(tx_pkt));

  // RX reply arrives at t=2085 (85ms latency)
  openhvac_test::set_millis(2085);
  uint8_t rx_pkt[] = {0x03, 0x04};
  bus.snoop_rx(rx_pkt, sizeof(rx_pkt));

  CHECK_EQ(bus.get_response_latency_ms(), 85u);
  CHECK_EQ(bus.get_consecutive_dropped_polls(), 0u);
}
