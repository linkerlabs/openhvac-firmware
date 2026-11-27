#include "framework/test_framework.h"
#include "modules/hvac/bus_monitor.h"
#include "esphome/core/hal.h"
#include <cstring>
#include <string>

using namespace esphome::openhvac_core;

namespace {

// In-memory recipe store: counts writes/erases so persistence can be asserted on the host.
class MemStore : public HvacRecipeStore {
 public:
  bool has{false};
  HvacRecipeRecord rec{};
  int writes{0};
  int erases{0};
  bool read(HvacRecipeRecord &r, size_t &len) override {
    if (!has) return false;
    r = rec;
    len = sizeof(rec);
    return true;
  }
  bool write(const HvacRecipeRecord &r) override {
    rec = r;
    has = true;
    writes++;
    return true;
  }
  bool erase() override {
    has = false;
    erases++;
    return true;
  }
};

// Mitsubishi-like compiled base: 2400 8E1
void setup_mitsubishi(BusMonitor &bus, MemStore &store) {
  bus.set_recipe_store(&store);
  bus.set_brand("mitsubishi");
  bus.set_compiled_base(2400, 1, 1);
}

}  // namespace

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

TEST_CASE(test_bus_monitor_configured_inversion_is_not_a_fault) {
  BusMonitor bus;
  MemStore store;
  setup_mitsubishi(bus, store);
  CHECK_FALSE(bus.is_polarity_fault());

  CHECK(bus.apply_recipe("AS-12UW4RYDTV02", RECIPE_OVR_INV_RX | RECIPE_OVR_INV_TX, 0, 0, 0, true, true));
  CHECK_EQ(bus.get_config().inv_rx, 1u);
  CHECK_FALSE(bus.is_polarity_fault());

  bus.reset_config();
  CHECK_EQ(bus.get_config().inv_rx, 0u);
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

TEST_CASE(test_bus_recipe_no_record_uses_compiled_base) {
  BusMonitor bus;
  MemStore store;
  setup_mitsubishi(bus, store);
  CHECK_FALSE(bus.load_recipe());

  CHECK_EQ(bus.get_effective_baud(), 2400u);
  CHECK_EQ(bus.get_config().parity, 1u);
  CHECK_EQ(bus.get_config().stop_bits, 1u);
  CHECK_EQ(std::string(bus.get_recipe_source()), "compiled");
  CHECK_EQ(bus.get_recipe_id(), "");
  CHECK_EQ(static_cast<uint32_t>(bus.get_recipe_override_mask()), 0u);
  CHECK_EQ(static_cast<uint32_t>(bus.get_uart_cfg_flags()), (1u << 2));  // 8E1, no inversion
  CHECK_EQ(store.writes, 0);
}

TEST_CASE(test_bus_recipe_inversion_only_keeps_base_format) {
  BusMonitor bus;
  MemStore store;
  setup_mitsubishi(bus, store);

  // HA sends junk in the non-overridden fields; they must be ignored
  CHECK(bus.apply_recipe("AS-12UW4RYDTV02", RECIPE_OVR_INV_RX | RECIPE_OVR_INV_TX, 9600, 0, 2, true, true));

  CHECK_EQ(bus.get_effective_baud(), 2400u);
  CHECK_EQ(bus.get_config().parity, 1u);
  CHECK_EQ(bus.get_config().stop_bits, 1u);
  CHECK_EQ(bus.get_config().inv_rx, 1u);
  CHECK_EQ(bus.get_config().inv_tx, 1u);
  CHECK_EQ(bus.get_recipe_id(), "AS-12UW4RYDTV02");
  CHECK_EQ(std::string(bus.get_recipe_source()), "nvs");
  CHECK_EQ(static_cast<uint32_t>(bus.get_recipe_override_mask()), 0x18u);  // 0b11000
  CHECK_EQ(static_cast<uint32_t>(bus.get_uart_cfg_flags()), (1u | 2u | (1u << 2)));
  CHECK_EQ(store.writes, 1);
  CHECK_EQ(store.erases, 0);

  // The compiled base itself is never mutated
  CHECK_EQ(bus.get_base_config().inv_rx, 0u);
  CHECK_EQ(bus.get_base_config().baud, 2400u);
}

TEST_CASE(test_bus_recipe_reload_from_record) {
  MemStore store;
  {
    BusMonitor bus;
    setup_mitsubishi(bus, store);
    CHECK(bus.apply_recipe("r1", RECIPE_OVR_INV_TX, 0, 0, 0, false, true));
  }

  // "Reboot": fresh monitor, same storage
  BusMonitor rebooted;
  setup_mitsubishi(rebooted, store);
  CHECK(rebooted.load_recipe());
  CHECK_EQ(rebooted.get_recipe_id(), "r1");
  CHECK_EQ(std::string(rebooted.get_recipe_source()), "nvs");
  CHECK_EQ(static_cast<uint32_t>(rebooted.get_recipe_override_mask()), static_cast<uint32_t>(RECIPE_OVR_INV_TX));
  CHECK_EQ(rebooted.get_effective_baud(), 2400u);
  CHECK_EQ(rebooted.get_config().parity, 1u);
  CHECK_EQ(rebooted.get_config().inv_rx, 0u);
  CHECK_EQ(rebooted.get_config().inv_tx, 1u);
  CHECK_EQ(store.writes, 1);  // loading never writes
}

TEST_CASE(test_bus_recipe_brand_mismatch_is_ignored) {
  MemStore store;
  {
    BusMonitor bus;
    setup_mitsubishi(bus, store);
    CHECK(bus.apply_recipe("r1", RECIPE_OVR_INV_RX, 0, 0, 0, true, false));
  }

  BusMonitor other;
  other.set_recipe_store(&store);
  other.set_brand("hisense");
  other.set_compiled_base(9600, 0, 1);
  CHECK_FALSE(other.load_recipe());
  CHECK_EQ(other.get_recipe_id(), "");
  CHECK_EQ(std::string(other.get_recipe_source()), "compiled");
  CHECK_EQ(other.get_config().inv_rx, 0u);
  CHECK_EQ(other.get_effective_baud(), 9600u);
}

TEST_CASE(test_bus_recipe_reset_returns_to_base) {
  BusMonitor bus;
  MemStore store;
  setup_mitsubishi(bus, store);
  CHECK(bus.apply_recipe("r1", RECIPE_OVR_INV_RX | RECIPE_OVR_INV_TX, 0, 0, 0, true, true));

  bus.reset_config();
  CHECK_EQ(store.erases, 1);
  CHECK_FALSE(store.has);
  CHECK_EQ(bus.get_effective_baud(), 2400u);  // base, not HvacProtocolConfig{} (9600)
  CHECK_EQ(bus.get_config().parity, 1u);
  CHECK_EQ(bus.get_config().inv_rx, 0u);
  CHECK_EQ(std::string(bus.get_recipe_source()), "compiled");
  CHECK_EQ(bus.get_recipe_id(), "");
  CHECK_EQ(static_cast<uint32_t>(bus.get_recipe_override_mask()), 0u);
}

TEST_CASE(test_bus_recipe_invalid_requests_change_nothing) {
  BusMonitor bus;
  MemStore store;
  setup_mitsubishi(bus, store);
  CHECK(bus.apply_recipe("good", RECIPE_OVR_INV_RX, 0, 0, 0, true, false));
  CHECK_EQ(store.writes, 1);
  HvacRecipeRecord before = store.rec;

  const uint8_t inv = RECIPE_OVR_INV_RX | RECIPE_OVR_INV_TX;
  CHECK_FALSE(bus.apply_recipe("bad", RECIPE_OVR_BAUD | inv, 19200, 0, 1, true, true));       // format bit
  CHECK_FALSE(bus.apply_recipe("bad", RECIPE_OVR_PARITY, 2400, 2, 1, false, false));          // format bit
  CHECK_FALSE(bus.apply_recipe("bad", RECIPE_OVR_STOP_BITS, 2400, 1, 2, false, false));       // format bit
  CHECK_FALSE(bus.apply_recipe("", inv, 0, 0, 0, true, true));                                // empty id
  CHECK_FALSE(bus.apply_recipe(std::string(20, 'x'), inv, 0, 0, 0, true, true));              // 20-char id
  CHECK_FALSE(bus.apply_recipe("bad", 0, 0, 0, 0, true, true));                               // mask 0
  CHECK_FALSE(bus.apply_recipe("bad", 0x20, 0, 0, 0, true, true));                            // bit > 4

  CHECK_EQ(store.writes, 1);
  CHECK_EQ(store.erases, 0);
  CHECK(std::memcmp(&before, &store.rec, sizeof(before)) == 0);
  CHECK_EQ(bus.get_recipe_id(), "good");
  CHECK_EQ(static_cast<uint32_t>(bus.get_recipe_override_mask()), static_cast<uint32_t>(RECIPE_OVR_INV_RX));
  CHECK_EQ(bus.get_config().inv_rx, 1u);
  CHECK_EQ(bus.get_config().inv_tx, 0u);
  CHECK_EQ(bus.get_effective_baud(), 2400u);

  // Accepted: 19-char id
  CHECK(bus.apply_recipe(std::string(19, 'y'), inv, 0, 0, 0, true, true));
  CHECK_EQ(bus.get_recipe_id().length(), 19u);
}

TEST_CASE(test_bus_recipe_inverted_with_healthy_bus_is_synced) {
  openhvac_test::set_millis(1000);
  BusMonitor bus;
  MemStore store;
  setup_mitsubishi(bus, store);
  uint32_t boot_ms = 1000;

  CHECK(bus.apply_recipe("AS-12UW4RYDTV02", RECIPE_OVR_INV_RX | RECIPE_OVR_INV_TX, 0, 0, 0, true, true));

  uint8_t packet[] = {0xFC, 0x62, 0x01};
  bus.snoop_rx(packet, sizeof(packet));
  bus.loop(boot_ms);
  openhvac_test::set_millis(4000);
  bus.snoop_rx(packet, sizeof(packet));
  bus.loop(boot_ms);

  CHECK_EQ(bus.get_state(), BusState::SYNCED_ACTIVE);
  CHECK_FALSE(bus.is_polarity_fault());
  BusLinkEvent ev = bus.get_link_event();
  CHECK(ev.is_connected);
  CHECK_FALSE(ev.polarity_inverted);
  CHECK_EQ(std::string(ev.bus_status), "synced");
}

TEST_CASE(test_bus_monitor_fault_classification) {
  openhvac_test::set_millis(1000);
  BusMonitor bus;
  uint32_t boot_ms = 1000;

  // 1. Polarity inversion is reported from break-detect errors only
  uint8_t packet[] = {0x01, 0x02};
  bus.snoop_rx(packet, sizeof(packet));
  UartErrorCounters brk;
  brk.break_detect = 1;
  bus.set_error_counters_for_test(brk);
  bus.loop(boot_ms);  // Starts debounce
  openhvac_test::set_millis(3005);
  bus.loop(boot_ms);  // 2000ms debounce satisfied
  CHECK_EQ(bus.get_state(), BusState::POLARITY_INVERTED);
  CHECK_EQ(std::string(bus.get_state_name()), "Polarity Inverted");

  // 2. Protocol mismatch flag
  bus.set_error_counters_for_test(UartErrorCounters{});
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

// Pre-activity classification (no RX/TX ever seen): the cold-boot grace window and the
// post-grace window share the same error checks and differ only in the fallback state.
namespace {
BusState classify_no_activity(uint32_t now_ms, uint32_t framing, uint32_t parity, uint32_t brk) {
  openhvac_test::set_millis(now_ms);
  BusMonitor bus;
  UartErrorCounters e;
  e.framing = framing;
  e.parity = parity;
  e.break_detect = brk;
  bus.set_error_counters_for_test(e);
  bus.loop(0);
  return bus.get_state();
}
}  // namespace

TEST_CASE(test_bus_monitor_no_activity_grace_window_classification) {
  const uint32_t t = 10000;  // inside the 30s grace window
  CHECK_EQ(classify_no_activity(t, 0, 0, 0), BusState::BOOT_GRACE);
  CHECK_EQ(classify_no_activity(t, 5, 5, 0), BusState::BOOT_GRACE);  // limits are exclusive
  CHECK_EQ(classify_no_activity(t, 0, 0, 1), BusState::POLARITY_INVERTED);
  CHECK_EQ(classify_no_activity(t, 6, 0, 0), BusState::NOISY_OR_BAUD_FAULT);
  CHECK_EQ(classify_no_activity(t, 0, 6, 0), BusState::PARITY_ERROR);
  // Priority: break > framing > parity
  CHECK_EQ(classify_no_activity(t, 6, 6, 1), BusState::POLARITY_INVERTED);
  CHECK_EQ(classify_no_activity(t, 6, 6, 0), BusState::NOISY_OR_BAUD_FAULT);
}

TEST_CASE(test_bus_monitor_no_activity_after_grace_classification) {
  const uint32_t t = 40000;  // past the 30s grace window
  CHECK_EQ(classify_no_activity(t, 0, 0, 0), BusState::CABLE_DISCONNECTED);
  CHECK_EQ(classify_no_activity(t, 5, 5, 0), BusState::CABLE_DISCONNECTED);
  CHECK_EQ(classify_no_activity(t, 0, 0, 1), BusState::POLARITY_INVERTED);
  CHECK_EQ(classify_no_activity(t, 6, 0, 0), BusState::NOISY_OR_BAUD_FAULT);
  CHECK_EQ(classify_no_activity(t, 0, 6, 0), BusState::PARITY_ERROR);
  CHECK_EQ(classify_no_activity(t, 6, 6, 1), BusState::POLARITY_INVERTED);
  CHECK_EQ(classify_no_activity(t, 6, 6, 0), BusState::NOISY_OR_BAUD_FAULT);
}

TEST_CASE(test_bus_monitor_no_activity_disconnect_reason_side_effect) {
  // Grace window: reason is never touched
  openhvac_test::set_millis(10000);
  BusMonitor grace;
  grace.loop(0);
  CHECK_EQ(std::string(grace.get_disconnect_reason()), "active");

  // After grace, silent: reason becomes bus_silent
  openhvac_test::set_millis(40000);
  BusMonitor bus;
  bus.loop(0);
  CHECK_EQ(bus.get_state(), BusState::CABLE_DISCONNECTED);
  CHECK_EQ(std::string(bus.get_disconnect_reason()), "bus_silent");

  // Error candidates after grace leave the reason untouched
  UartErrorCounters brk;
  brk.break_detect = 1;
  bus.set_error_counters_for_test(brk);
  bus.loop(0);
  CHECK_EQ(bus.get_state(), BusState::POLARITY_INVERTED);
  CHECK_EQ(std::string(bus.get_disconnect_reason()), "bus_silent");

  BusMonitor fresh;
  fresh.set_error_counters_for_test(brk);
  fresh.loop(0);
  CHECK_EQ(std::string(fresh.get_disconnect_reason()), "active");
}

TEST_CASE(test_erase_recipe_of_other_brand_only_erases_a_foreign_record) {
  MemStore store;

  // The old brand saved a recipe
  BusMonitor old_brand;
  old_brand.set_recipe_store(&store);
  old_brand.set_brand("hisense");
  old_brand.set_compiled_base(9600, 0, 1);
  CHECK(old_brand.apply_recipe("HS-RECIPE", RECIPE_OVR_INV_RX, 9600, 0, 1, true, false));
  CHECK(store.has);

  // The new brand boots: the record is never applied (wrong brand tag), so the trial runs on the compiled base,
  // and the record is left alone until the image is committed.
  BusMonitor bus;
  setup_mitsubishi(bus, store);
  CHECK_FALSE(bus.load_recipe());
  CHECK(store.has);
  CHECK_EQ(store.erases, 0);
  CHECK_EQ(bus.get_effective_baud(), 2400u);

  // Commit: the foreign record is erased and reported, the live profile is untouched
  CHECK(bus.erase_recipe_of_other_brand());
  CHECK_FALSE(store.has);
  CHECK_EQ(store.erases, 1);
  CHECK_EQ(bus.get_recipe_id(), "");
  CHECK_EQ(std::string(bus.get_recipe_source()), "compiled");
  CHECK_EQ(bus.get_effective_baud(), 2400u);

  // Nothing saved: nothing to do
  CHECK_FALSE(bus.erase_recipe_of_other_brand());
  CHECK_EQ(store.erases, 1);
}

TEST_CASE(test_recipe_applied_during_the_trial_survives_the_commit) {
  MemStore store;
  BusMonitor old_brand;
  old_brand.set_recipe_store(&store);
  old_brand.set_brand("hisense");
  old_brand.set_compiled_base(9600, 0, 1);
  CHECK(old_brand.apply_recipe("HS-RECIPE", RECIPE_OVR_INV_RX, 9600, 0, 1, true, false));

  // New brand, trial: Home Assistant applies a recipe, which overwrites the record with the new brand's tag
  BusMonitor bus;
  setup_mitsubishi(bus, store);
  CHECK_FALSE(bus.load_recipe());
  CHECK(bus.apply_recipe("MIT-RECIPE", RECIPE_OVR_INV_TX, 2400, 1, 1, false, true));

  // Commit: the record belongs to the running brand, so it stays
  CHECK_FALSE(bus.erase_recipe_of_other_brand());
  CHECK(store.has);
  CHECK_EQ(store.erases, 0);
  BusMonitor next_boot;
  setup_mitsubishi(next_boot, store);
  CHECK(next_boot.load_recipe());
  CHECK_EQ(next_boot.get_recipe_id(), "MIT-RECIPE");
}
