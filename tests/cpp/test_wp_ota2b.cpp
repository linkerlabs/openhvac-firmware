// WP-OTA-2b: board-test findings. The diag TCP banner must arrive whole even when the socket takes only partial
// writes or reports EAGAIN, and "Prev Uptime" must be the previous boot's uptime, latched once per boot.
#include "framework/test_framework.h"
#include "esphome/core/hal.h"
#include "test_helpers.h"
#include "modules/lifecycle/system_lifecycle.h"
#include "modules/telemetry/diag_tx.h"
#include <cstdint>
#include <string>
#include <vector>

using namespace esphome::openhvac_core;

namespace {

// Models the LwIP send path that dropped the banner lines on the board: every send() call occupies one segment
// (TCP_NODELAY), at most `max_segments` can be unacknowledged, a segment holds at most `segment_bytes`, and the
// peer's ACK only arrives after `ack_after_ticks` yields.
struct SimSocket {
  size_t max_segments{16};
  size_t segment_bytes{1440};
  uint32_t ack_after_ticks{8};
  size_t queued{0};
  uint32_t ticks{0};
  uint32_t calls{0};
  std::string received;

  int send(const uint8_t *data, size_t len) {
    calls++;
    if (queued >= max_segments) {
      return 0;  // EAGAIN although the byte buffer has room
    }
    const size_t n = len < segment_bytes ? len : segment_bytes;
    received.append(reinterpret_cast<const char *>(data), n);
    queued++;
    return static_cast<int>(n);
  }
  void wait() {
    ticks++;
    if (ticks % ack_after_ticks == 0) {
      queued = 0;
    }
  }
};

// The banner as the board produced it: many tiny pieces (art lines, CRLFs, key/value lines)
std::vector<std::string> banner_pieces(std::string &whole) {
  std::vector<std::string> pieces;
  for (int i = 0; i < 12; i++) {
    pieces.push_back("  ASCII ART ROW " + std::to_string(i) + " ........................");
    pieces.push_back("\r\n");
  }
  const char *keys[] = {"Firmware Version", "Build Tracking", "IP Address", "Diagnostic Link", "Hardware Variant",
                        "HVAC Integration", "Power Topology"};
  for (const char *key : keys) {
    pieces.push_back(std::string(" ") + key + std::string(" : value of that line\r\n"));
  }
  for (const std::string &p : pieces) {
    whole += p;
  }
  return pieces;
}

// The pre-fix behavior: every piece is its own send with a private 5-tick retry allowance
size_t send_pieces_one_by_one(SimSocket &sock, const std::vector<std::string> &pieces) {
  size_t delivered = 0;
  for (const std::string &p : pieces) {
    uint8_t budget = 5;
    bool fatal = false;
    delivered += diag_tx::send_all([&](const uint8_t *d, size_t n) { return sock.send(d, n); }, [&]() { sock.wait(); },
                                   reinterpret_cast<const uint8_t *>(p.data()), p.size(), &budget, &fatal);
  }
  return delivered;
}

// What DiagServer does in reliable mode: coalesce into the batch, flush when full and at the end
size_t send_pieces_batched(SimSocket &sock, const std::vector<std::string> &pieces, uint8_t *budget) {
  diag_tx::Batch batch;
  size_t delivered = 0;
  bool fatal = false;
  auto flush = [&]() {
    delivered += diag_tx::send_all([&](const uint8_t *d, size_t n) { return sock.send(d, n); }, [&]() { sock.wait(); },
                                   batch.data(), batch.size(), budget, &fatal);
    batch.clear();
  };
  for (const std::string &p : pieces) {
    const uint8_t *d = reinterpret_cast<const uint8_t *>(p.data());
    size_t len = p.size();
    while (len > 0) {
      const size_t n = batch.append(d, len);
      d += n;
      len -= n;
      if (batch.full()) {
        flush();
      }
    }
  }
  flush();
  return delivered;
}

}  // namespace

TEST_CASE(test_diag_banner_pieces_sent_one_by_one_lose_lines_on_a_segment_limited_socket) {
  // Reproduces the board bug: lines after the art vanish while the early and late ones arrive
  SimSocket sock;
  std::string whole;
  const std::vector<std::string> pieces = banner_pieces(whole);
  const size_t delivered = send_pieces_one_by_one(sock, pieces);
  CHECK(delivered < whole.size());
  CHECK_NE(sock.received, whole);
}

TEST_CASE(test_diag_banner_batched_arrives_whole_on_a_segment_limited_socket) {
  SimSocket sock;
  std::string whole;
  const std::vector<std::string> pieces = banner_pieces(whole);
  uint8_t budget = diag_tx::STALL_BUDGET_TICKS;
  const size_t delivered = send_pieces_batched(sock, pieces, &budget);
  CHECK_EQ(delivered, whole.size());
  CHECK_EQ(sock.received, whole);
  // A handful of writes instead of ~30, and no waiting at all
  CHECK(sock.calls <= 3u);
  CHECK_EQ(sock.ticks, 0u);
}

TEST_CASE(test_diag_banner_arrives_whole_when_the_socket_takes_partial_writes) {
  SimSocket sock;
  sock.segment_bytes = 90;  // tiny send buffer: every call is a partial write
  sock.max_segments = 1000;
  std::string whole;
  const std::vector<std::string> pieces = banner_pieces(whole);
  uint8_t budget = diag_tx::STALL_BUDGET_TICKS;
  const size_t delivered = send_pieces_batched(sock, pieces, &budget);
  CHECK_EQ(delivered, whole.size());
  CHECK_EQ(sock.received, whole);
}

TEST_CASE(test_diag_banner_arrives_whole_after_a_short_eagain_stall) {
  SimSocket sock;
  sock.segment_bytes = 200;
  sock.max_segments = 2;  // window full after two segments, ACK after 3 ticks
  sock.ack_after_ticks = 3;
  std::string whole;
  const std::vector<std::string> pieces = banner_pieces(whole);
  uint8_t budget = diag_tx::STALL_BUDGET_TICKS;
  const size_t delivered = send_pieces_batched(sock, pieces, &budget);
  CHECK_EQ(delivered, whole.size());
  CHECK_EQ(sock.received, whole);
  CHECK(sock.ticks > 0u);
  CHECK(sock.ticks <= diag_tx::STALL_BUDGET_TICKS);
}

TEST_CASE(test_diag_send_stall_is_bounded_by_the_total_budget) {
  // A client that never ACKs: the loop may wait at most STALL_BUDGET_TICKS ticks (about 60 ms) in total
  SimSocket sock;
  sock.max_segments = 0;
  sock.ack_after_ticks = 1000000;
  const std::string text(900, 'x');
  uint8_t budget = diag_tx::STALL_BUDGET_TICKS;
  bool fatal = false;
  const size_t sent = diag_tx::send_all([&](const uint8_t *d, size_t n) { return sock.send(d, n); }, [&]() { sock.wait(); },
                                        reinterpret_cast<const uint8_t *>(text.data()), text.size(), &budget, &fatal);
  CHECK_EQ(sent, 0u);
  CHECK_FALSE(fatal);
  CHECK_EQ(sock.ticks, static_cast<uint32_t>(diag_tx::STALL_BUDGET_TICKS));
  CHECK_EQ(budget, 0u);

  // The live path (no budget) never waits
  uint8_t none = 0;
  SimSocket live;
  live.max_segments = 0;
  const size_t live_sent = diag_tx::send_all([&](const uint8_t *d, size_t n) { return live.send(d, n); }, [&]() { live.wait(); },
                                             reinterpret_cast<const uint8_t *>(text.data()), text.size(), &none, &fatal);
  CHECK_EQ(live_sent, 0u);
  CHECK_EQ(live.ticks, 0u);
}

TEST_CASE(test_diag_send_reports_a_fatal_socket_error) {
  uint8_t budget = diag_tx::STALL_BUDGET_TICKS;
  bool fatal = false;
  const uint8_t data[4] = {1, 2, 3, 4};
  const size_t sent = diag_tx::send_all([](const uint8_t *, size_t) { return -1; }, []() {}, data, sizeof(data), &budget, &fatal);
  CHECK_EQ(sent, 0u);
  CHECK(fatal);
}

TEST_CASE(test_diag_batch_fills_to_capacity_and_clears) {
  diag_tx::Batch batch;
  const std::string chunk(700, 'a');
  CHECK_EQ(batch.append(reinterpret_cast<const uint8_t *>(chunk.data()), chunk.size()), 700u);
  CHECK_FALSE(batch.full());
  CHECK_EQ(batch.append(reinterpret_cast<const uint8_t *>(chunk.data()), chunk.size()), diag_tx::BATCH_CAPACITY - 700u);
  CHECK(batch.full());
  CHECK_EQ(batch.append(reinterpret_cast<const uint8_t *>(chunk.data()), 1), 0u);
  batch.clear();
  CHECK(batch.empty());
}

// ---------------------------------------------------------------------------------------------
// Prev Uptime
// ---------------------------------------------------------------------------------------------

TEST_CASE(test_prev_uptime_is_latched_at_boot_and_stays_constant) {
  test::reset_test_rtc();
  const uint32_t token = 0x11112222;

  // First boot after cold power-on: there is no previous boot
  SystemLifecycle boot1;
  boot1.init(token);
  CHECK_EQ(SystemLifecycle::get_prev_uptime_sec(), 0u);
  openhvac_test::set_millis(61000);
  boot1.poll_runtime(61000);

  // Warm reboot of the same image: Prev Uptime is boot 1's last uptime ...
  SystemLifecycle boot2;
  boot2.init(token);
  CHECK_EQ(SystemLifecycle::get_prev_uptime_sec(), 61u);
  // ... and does not follow this boot's live uptime (the board showed 100 = the current uptime)
  openhvac_test::set_millis(100000);
  boot2.poll_runtime(100000);
  CHECK_EQ(SystemLifecycle::get_prev_uptime_sec(), 61u);
  CHECK_EQ(boot2.snapshot().prev_uptime_s, 61u);
}

TEST_CASE(test_prev_uptime_survives_an_image_change) {
  test::reset_test_rtc();

  SystemLifecycle old_image;
  old_image.init(0xAAAA0001);
  openhvac_test::set_millis(75000);
  old_image.poll_runtime(75000);

  // OTA reboot into a different image: the fresh-image branch clears the live field, the latch already holds 75
  SystemLifecycle new_image;
  new_image.init(0xBBBB0002);
  CHECK_EQ(SystemLifecycle::get_prev_uptime_sec(), 75u);
  openhvac_test::set_millis(3000);
  new_image.poll_runtime(3000);
  CHECK_EQ(SystemLifecycle::get_prev_uptime_sec(), 75u);
  openhvac_test::reset_millis();
}
