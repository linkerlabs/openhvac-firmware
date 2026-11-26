#include "framework/test_framework.h"
#include "stubs/diag_server_mock.h"
#include "modules/telemetry/diag_orchestrator.h"
#include "modules/telemetry/diag_server.h"
#include "modules/telemetry/flight_log_buffer.h"
#include <cstring>
#include <string>

using namespace esphome::openhvac_core;
using namespace openhvac_test;

namespace {

// Test fixture: a connected mock client, an orchestrator wired to it, and a flight log.
struct Rig {
  DiagServer server;
  FlightLogBuffer flight_log;
  DiagOrchestrator orchestrator;

  Rig() {
    this->orchestrator.setup(&this->server, &this->flight_log);
    clear_diag_capture();
    set_diag_client_connected(this->server, true);
  }

  // Fill the boot zone with `lines` log records (~100 bytes each) and return the resulting byte count.
  size_t fill_boot_log(int lines) {
    char msg[100];
    memset(msg, 'A', sizeof(msg) - 1);
    msg[sizeof(msg) - 1] = '\0';
    for (int i = 0; i < lines; i++) {
      // 20 s+ keeps log timestamps disjoint from the bus-frame timestamps asserted in tests
      this->flight_log.record(20000 + static_cast<uint32_t>(i) * 100, "UART", msg, strlen(msg));
    }
    return this->flight_log.get_boot_bytes_used();
  }

  void run_until_live(int max_ticks = 200) {
    for (int i = 0; i < max_ticks && this->orchestrator.get_phase() != OrchestratorPhase::LIVE_STREAMING; i++) {
      this->orchestrator.loop();
    }
  }
};

bool contains(const std::string &haystack, const char *needle) {
  return haystack.find(needle) != std::string::npos;
}

}  // namespace

TEST_CASE(test_diag_orchestrator_initial_state) {
  Rig rig;

  CHECK_EQ(rig.orchestrator.get_phase(), OrchestratorPhase::IDLE);
  CHECK_FALSE(rig.orchestrator.is_semaphore_held());
  CHECK_EQ(rig.orchestrator.get_held_frame_count(), 0u);
  CHECK_EQ(rig.orchestrator.get_replay_cursor(), 0u);
}

TEST_CASE(test_diag_orchestrator_connect_without_boot_log_drains_paced) {
  Rig rig;
  rig.orchestrator.on_client_connected();

  // Empty boot zone: connect skips replay but still holds the semaphore until the drain completes
  CHECK_EQ(rig.orchestrator.get_phase(), OrchestratorPhase::DRAIN_HOLD_BUFFER);
  CHECK(rig.orchestrator.is_semaphore_held());

  const uint8_t payload[2] = {0xAA, 0xBB};
  for (uint32_t i = 1; i <= 5; i++) {
    rig.orchestrator.post_bus_frame(i * 1000, "RX <-", payload, sizeof(payload));
  }
  CHECK_EQ(rig.orchestrator.get_held_frame_count(), 5u);
  CHECK(get_diag_sent_text().empty());

  // Tick 1: sniffer notice + DRAIN_FRAMES_PER_TICK frames, still held
  rig.orchestrator.loop();
  CHECK(contains(get_diag_sent_text(), "LIVE BUS SNIFFER ACTIVE"));
  CHECK_EQ(rig.orchestrator.get_held_frame_count(), 3u);
  CHECK_EQ(rig.orchestrator.get_phase(), OrchestratorPhase::DRAIN_HOLD_BUFFER);

  rig.orchestrator.loop();
  CHECK_EQ(rig.orchestrator.get_held_frame_count(), 1u);
  CHECK_EQ(rig.orchestrator.get_phase(), OrchestratorPhase::DRAIN_HOLD_BUFFER);

  rig.orchestrator.loop();
  CHECK_EQ(rig.orchestrator.get_held_frame_count(), 0u);
  CHECK_EQ(rig.orchestrator.get_phase(), OrchestratorPhase::LIVE_STREAMING);
  CHECK_FALSE(rig.orchestrator.is_semaphore_held());

  // Chronological order preserved, notice emitted exactly once, millisecond-exact timestamps
  const std::string &out = get_diag_sent_text();
  CHECK(out.find("[+01.000s] RX <- [02B] AA BB") < out.find("[+05.000s] RX <- [02B] AA BB"));
  CHECK_EQ(out.find("LIVE BUS SNIFFER ACTIVE", out.find("LIVE BUS SNIFFER ACTIVE") + 1), std::string::npos);
}

TEST_CASE(test_diag_orchestrator_hold_queue_evicts_oldest_and_reports) {
  Rig rig;
  rig.fill_boot_log(3);
  rig.orchestrator.on_client_connected();
  CHECK_EQ(rig.orchestrator.get_phase(), OrchestratorPhase::REPLAY_BOOT_LOG);

  uint8_t large_payload[256];
  for (size_t i = 0; i < sizeof(large_payload); i++) {
    large_payload[i] = static_cast<uint8_t>(i & 0xFF);
  }
  // 18 frames into a 16-deep queue: frames 1 and 2 are evicted
  for (uint32_t i = 1; i <= 18; i++) {
    large_payload[0] = static_cast<uint8_t>(i);
    rig.orchestrator.post_bus_frame(i * 100, "RX <-", large_payload, sizeof(large_payload));
  }
  CHECK_EQ(rig.orchestrator.get_held_frame_count(), DiagOrchestrator::MAX_HELD_FRAMES);
  CHECK_EQ(rig.orchestrator.get_dropped_frames(), 2u);

  clear_diag_capture();
  rig.run_until_live();
  CHECK_EQ(rig.orchestrator.get_phase(), OrchestratorPhase::LIVE_STREAMING);

  const std::string &out = get_diag_sent_text();
  CHECK_EQ(out.find("[+00.100s]"), std::string::npos);
  CHECK_EQ(out.find("[+00.200s]"), std::string::npos);
  CHECK(contains(out, "[+00.300s] RX <- [256B] 03"));
  CHECK(contains(out, "[+01.800s] RX <- [256B] 12"));
  CHECK(contains(out, "[replay gate: 2 frame(s) evicted, 0 log/status line(s) suppressed]"));
}

TEST_CASE(test_diag_orchestrator_oversized_frame_is_clamped_to_256) {
  Rig rig;
  rig.orchestrator.on_client_connected();
  rig.run_until_live();

  uint8_t big[300];
  memset(big, 0x5A, sizeof(big));
  clear_diag_capture();
  rig.orchestrator.post_bus_frame(1500, "TX ->", big, sizeof(big));

  const std::string &out = get_diag_sent_text();
  CHECK(contains(out, "[+01.500s] TX -> [256B] 5A 5A"));
  // Header + 256 * "5A " + CRLF, nothing truncated mid-byte
  CHECK_EQ(out.size(), std::strlen("[+01.500s] TX -> [256B] ") + 256 * 3 + 2);
  CHECK_EQ(out.substr(out.size() - 2), "\r\n");
}

TEST_CASE(test_diag_orchestrator_paced_chunk_replay_and_stall) {
  Rig rig;
  const size_t total = rig.fill_boot_log(15);
  CHECK(total > 1000u);
  rig.orchestrator.on_client_connected();
  clear_diag_capture();

  // Tick 1/2: 512-byte chunks
  rig.orchestrator.loop();
  CHECK_EQ(rig.orchestrator.get_replay_cursor(), 512u);
  CHECK_EQ(get_diag_watchdog_kicks(), 1u);
  rig.orchestrator.loop();
  CHECK_EQ(rig.orchestrator.get_replay_cursor(), 1024u);

  // Full TCP window: no progress, no watchdog kick, no blocking, phase unchanged
  set_diag_chunk_behavior(0);
  const size_t kicks = get_diag_watchdog_kicks();
  for (int i = 0; i < 5; i++) {
    rig.orchestrator.loop();
  }
  CHECK_EQ(rig.orchestrator.get_replay_cursor(), 1024u);
  CHECK_EQ(get_diag_watchdog_kicks(), kicks);
  CHECK_EQ(rig.orchestrator.get_phase(), OrchestratorPhase::REPLAY_BOOT_LOG);

  // Partial acceptance: cursor advances by exactly what the socket took
  set_diag_chunk_behavior(100);
  rig.orchestrator.loop();
  CHECK_EQ(rig.orchestrator.get_replay_cursor(), 1124u);

  // Window reopens: replay finishes, byte-exact, divider then drain then live
  set_diag_chunk_behavior(SIZE_MAX);
  rig.run_until_live();
  CHECK_EQ(rig.orchestrator.get_replay_cursor(), total);
  CHECK_EQ(rig.orchestrator.get_phase(), OrchestratorPhase::LIVE_STREAMING);
  CHECK(contains(get_diag_sent_text(), "-----------------------------------------------------------------\r\n\r\n"));
  CHECK(contains(get_diag_sent_text(), "LIVE BUS SNIFFER ACTIVE"));
}

TEST_CASE(test_diag_orchestrator_fatal_send_error_resets_session) {
  Rig rig;
  rig.fill_boot_log(15);
  rig.orchestrator.on_client_connected();

  const uint8_t payload[1] = {0x01};
  rig.orchestrator.post_bus_frame(100, "RX <-", payload, 1);
  CHECK_EQ(rig.orchestrator.get_held_frame_count(), 1u);

  set_diag_chunk_behavior(SIZE_MAX, true);
  rig.orchestrator.loop();

  CHECK_EQ(rig.orchestrator.get_phase(), OrchestratorPhase::IDLE);
  CHECK_EQ(rig.orchestrator.get_held_frame_count(), 0u);
  CHECK_EQ(rig.orchestrator.get_replay_cursor(), 0u);
  CHECK_FALSE(rig.server.is_client_connected());
}

TEST_CASE(test_diag_orchestrator_disconnect_detected_in_loop_and_reconnect_resets) {
  Rig rig;
  rig.fill_boot_log(15);
  rig.orchestrator.on_client_connected();
  rig.orchestrator.loop();
  const uint8_t payload[1] = {0x01};
  rig.orchestrator.post_bus_frame(100, "RX <-", payload, 1);
  CHECK(rig.orchestrator.get_replay_cursor() > 0u);

  // Client vanishes between ticks
  set_diag_client_connected(rig.server, false);
  rig.orchestrator.loop();
  CHECK_EQ(rig.orchestrator.get_phase(), OrchestratorPhase::IDLE);
  CHECK_EQ(rig.orchestrator.get_held_frame_count(), 0u);

  // Frames with no client are ignored, not queued
  rig.orchestrator.post_bus_frame(200, "RX <-", payload, 1);
  CHECK_EQ(rig.orchestrator.get_held_frame_count(), 0u);

  // New client: session starts from scratch (replay from byte 0)
  set_diag_client_connected(rig.server, true);
  rig.orchestrator.on_client_connected();
  CHECK_EQ(rig.orchestrator.get_phase(), OrchestratorPhase::REPLAY_BOOT_LOG);
  CHECK_EQ(rig.orchestrator.get_replay_cursor(), 0u);
  CHECK_EQ(rig.orchestrator.get_held_frame_count(), 0u);
  CHECK_EQ(rig.orchestrator.get_dropped_frames(), 0u);
}

TEST_CASE(test_diag_orchestrator_banner_is_reliable_and_ordered_before_boot_log) {
  Rig rig;
  rig.fill_boot_log(3);
  int banner_calls = 0;
  OrchestratorPhase phase_seen_in_banner = OrchestratorPhase::IDLE;
  rig.orchestrator.on_client_connected([&](DiagServer &stream) {
    banner_calls++;
    phase_seen_in_banner = rig.orchestrator.get_phase();
    stream.send("BANNER_TEXT\r\n");
  });

  CHECK_EQ(banner_calls, 1);
  // Semaphore is already held while the banner is emitted
  CHECK_EQ(phase_seen_in_banner, OrchestratorPhase::REPLAY_BOOT_LOG);

  const std::string &out = get_diag_sent_text();
  CHECK(out.find("BANNER_TEXT") < out.find("--- BOOT HVAC LOG CAPTURE"));
  // Everything sent during connect (banner + boot headers) used reliable mode...
  const size_t connect_bytes = out.size();
  CHECK_EQ(get_diag_reliable_bytes(), connect_bytes);

  // ...and the mode is switched off again: paced chunks and live writes are not counted as reliable
  rig.orchestrator.loop();
  rig.server.send("LIVE\r\n");
  CHECK_EQ(get_diag_reliable_bytes(), connect_bytes);
}

TEST_CASE(test_diag_orchestrator_live_gate_counts_and_reports_suppressed_writes) {
  Rig rig;
  rig.fill_boot_log(3);
  rig.orchestrator.on_client_connected();
  clear_diag_capture();

  // Held: every non-frame producer is gated and counted
  CHECK(rig.orchestrator.live_stream() == nullptr);
  rig.orchestrator.post_line("GATED_LINE\r\n");
  CHECK(get_diag_sent_text().empty());
  CHECK_EQ(rig.orchestrator.get_suppressed_writes(), 2u);

  rig.run_until_live();
  CHECK(contains(get_diag_sent_text(), "[replay gate: 0 frame(s) evicted, 2 log/status line(s) suppressed]"));
  CHECK_FALSE(contains(get_diag_sent_text(), "GATED_LINE"));

  // Live: gate opens, no counting
  CHECK(rig.orchestrator.live_stream() == &rig.server);
  clear_diag_capture();
  rig.orchestrator.post_line("LIVE_LINE\r\n");
  CHECK_EQ(get_diag_sent_text(), "LIVE_LINE\r\n");
  CHECK_EQ(rig.orchestrator.get_suppressed_writes(), 0u);
}

TEST_CASE(test_diag_orchestrator_live_gate_closed_without_client_or_server) {
  DiagOrchestrator unwired;
  CHECK(unwired.live_stream() == nullptr);
  unwired.post_line("x");
  const uint8_t b = 1;
  unwired.post_bus_frame(1, "RX <-", &b, 1);
  unwired.loop();
  CHECK_EQ(unwired.get_phase(), OrchestratorPhase::IDLE);

  Rig rig;
  set_diag_client_connected(rig.server, false);
  CHECK(rig.orchestrator.live_stream() == nullptr);
  CHECK_EQ(rig.orchestrator.get_suppressed_writes(), 0u);
}
