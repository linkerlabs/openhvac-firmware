// Compact hex of bus frames in the boot capture: the pure formatter (frame_hex.h) and the FlightLogBuffer behaviour built on it
// (compact body, `=prev xN` for an identical repeat in the same direction). The live log and the TCP stream are NOT touched.
// docs/indepth/telemetry_and_diagnostics.md, "Boot capture".

#include "framework/test_framework.h"
#include "modules/telemetry/diag_server.h"
#include "modules/telemetry/flight_log_buffer.h"
#include "modules/telemetry/frame_hex.h"

#include <cstdint>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

namespace openhvac_test {
const std::string &get_diag_sent_text();
void clear_diag_capture();
void set_diag_client_connected(esphome::openhvac_core::DiagServer &server, bool connected);
}  // namespace openhvac_test

using namespace esphome::openhvac_core;

namespace {

std::string compact(const std::vector<uint8_t> &frame) {
  std::string out;
  frame_hex::format_compact(frame.data(), frame.size(), [&](const char *chunk, size_t n) { out.append(chunk, n); });
  return out;
}

// Independent decoder: tokens are split by spaces; `XXxN` is a run, anything else is a word of hex pairs.
std::vector<uint8_t> expand(const std::string &text) {
  std::vector<uint8_t> out;
  auto nibble = [](char c) -> int { return (c >= '0' && c <= '9') ? c - '0' : (c - 'A' + 10); };
  size_t i = 0;
  while (i < text.size()) {
    size_t j = text.find(' ', i);
    if (j == std::string::npos) {
      j = text.size();
    }
    const std::string tok = text.substr(i, j - i);
    const size_t x = tok.find('x');
    if (x != std::string::npos) {
      const uint8_t b = static_cast<uint8_t>(nibble(tok[0]) * 16 + nibble(tok[1]));
      const size_t count = static_cast<size_t>(std::stoul(tok.substr(x + 1)));
      out.insert(out.end(), count, b);
    } else {
      for (size_t k = 0; k + 1 < tok.size(); k += 2) {
        out.push_back(static_cast<uint8_t>(nibble(tok[k]) * 16 + nibble(tok[k + 1])));
      }
    }
    i = j + 1;
  }
  return out;
}

// The 160-byte status frame of the field capture (126 zero bytes), exactly as the bench log shows it.
std::vector<uint8_t> rx_status_frame() {
  static const char *const text =
      "F4 F5 01 40 97 01 00 FE 01 01 01 01 00 66 00 01 01 00 20 1A " 
      "12 11 80 80 00 01 A1 00 00 00 00 00 00 00 00 00 00 00 05 00 " 
      "00 00 00 00 01 03 12 00 00 00 DE 00 00 00 00 00 C8 00 00 00 " 
      "02 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 " 
      "00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 " 
      "00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 " 
      "00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 " 
      "00 00 00 00 C8 00 00 00 00 00 00 00 00 00 00 00 06 CD F4 FB";
  std::vector<uint8_t> f;
  std::istringstream tokens(text);
  std::string tok;
  while (tokens >> tok) {
    f.push_back(static_cast<uint8_t>(std::stoul(tok, nullptr, 16)));
  }
  return f;
}

std::string dump_of(FlightLogBuffer &log) {
  DiagServer diag;
  openhvac_test::clear_diag_capture();
  openhvac_test::set_diag_client_connected(diag, true);
  log.dump_to(diag);
  return openhvac_test::get_diag_sent_text();
}

size_t count_of(const std::string &hay, const std::string &needle) {
  size_t n = 0;
  for (size_t p = hay.find(needle); p != std::string::npos; p = hay.find(needle, p + needle.size())) {
    n++;
  }
  return n;
}

}  // namespace

// ---------------------------------------------------------------------------
// The pure formatter
// ---------------------------------------------------------------------------

TEST_CASE(frame_hex_literal_bytes_have_no_separator) {
  CHECK_EQ(compact({}), "");
  CHECK_EQ(compact({0xF4}), "F4");
  CHECK_EQ(compact({0xF4, 0xF5, 0x00, 0x40, 0x0C}), "F4F500400C");
  CHECK_EQ(compact({0x0A, 0xBC, 0xDE, 0xFF}), "0ABCDEFF");  // uppercase, two digits per byte
}

TEST_CASE(frame_hex_runs_start_at_four_equal_bytes) {
  CHECK_EQ(frame_hex::MIN_RUN, 4u);
  CHECK_EQ(compact({0x00, 0x00, 0x00}), "000000");  // three equal bytes stay literal (a run token would not be shorter)
  CHECK_EQ(compact({0x00, 0x00, 0x00, 0x00}), "00x4");
  CHECK_EQ(compact({0xAB, 0xAB, 0xAB, 0xAB, 0xAB}), "ABx5");
}

TEST_CASE(frame_hex_run_tokens_are_separated_by_exactly_one_space) {
  CHECK_EQ(compact({0x01, 0x00, 0x00, 0x00, 0x00, 0x02}), "01 00x4 02");          // literal, run, literal
  CHECK_EQ(compact({0x00, 0x00, 0x00, 0x00, 0x02, 0x03}), "00x4 0203");           // run first
  CHECK_EQ(compact({0x02, 0x03, 0x00, 0x00, 0x00, 0x00}), "0203 00x4");           // run last
  CHECK_EQ(compact({0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF}), "00x4 FFx4");  // two runs in a row
  CHECK_EQ(compact({0x01, 0x02, 0x00, 0x00, 0x00, 0x00, 0x03, 0x04, 0x05}), "0102 00x4 030405");
}

TEST_CASE(frame_hex_counts_above_nine_use_every_digit) {
  std::vector<uint8_t> f(83, 0x00);
  CHECK_EQ(compact(f), "00x83");
  std::vector<uint8_t> g(256, 0xEE);
  CHECK_EQ(compact(g), "EEx256");
}

TEST_CASE(frame_hex_golden_frames_of_the_field_capture) {
  // The TX poll and the 160-byte RX status frame from the bench log (AC replies the same frame every 2 s)
  const std::vector<uint8_t> tx = {0xF4, 0xF5, 0x00, 0x40, 0x0C, 0x00, 0x00, 0x01, 0x01, 0xFE, 0x01,
                                   0x00, 0x00, 0x66, 0x00, 0x00, 0x00, 0x01, 0xB3, 0xF4, 0xFB};
  CHECK_EQ(compact(tx), "F4F500400C00000101FE0100006600000001B3F4FB");
  const std::vector<uint8_t> rx = rx_status_frame();
  const std::string text = compact(rx);
  CHECK_EQ(text,
           "F4F50140970100FE 01x4 006600010100201A121180800001A1 00x11 05 00x5 010312000000DE 00x5 C800000002 00x83 C8 00x11 "
           "06CDF4FB");
  CHECK(text.size() < rx.size() * 2u / 2u);  // 121 characters for 160 bytes (the spaced format needs 480)
  CHECK(expand(text) == rx);
}

TEST_CASE(frame_hex_roundtrips_every_shape_across_the_chunk_boundary) {
  // Lengths 0..256 of three patterns: no runs, one long run, and short runs mixed with literals. The 48-character chunk
  // boundary falls inside tokens for most of them.
  for (size_t len = 1; len <= 256; len++) {
    std::vector<uint8_t> alternating(len), constant(len, 0x7E), mixed(len);
    for (size_t i = 0; i < len; i++) {
      alternating[i] = static_cast<uint8_t>(i % 2 == 0 ? 0x10 : 0x20);
      mixed[i] = static_cast<uint8_t>((i / 5) % 3 == 0 ? 0x00 : (i * 7) & 0xFF);
    }
    CHECK(expand(compact(alternating)) == alternating);
    CHECK(expand(compact(constant)) == constant);
    CHECK(expand(compact(mixed)) == mixed);
  }
}

TEST_CASE(frame_hex_hands_over_chunks_of_at_most_the_chunk_size) {
  std::vector<uint8_t> f(100);
  for (size_t i = 0; i < f.size(); i++) {
    f[i] = static_cast<uint8_t>(i);  // no runs: 200 characters
  }
  size_t chunks = 0;
  size_t largest = 0;
  std::string out;
  frame_hex::format_compact(f.data(), f.size(), [&](const char *c, size_t n) {
    chunks++;
    largest = n > largest ? n : largest;
    out.append(c, n);
  });
  CHECK(largest <= frame_hex::CHUNK);
  CHECK(chunks >= 200u / frame_hex::CHUNK);
  CHECK_EQ(out.size(), 200u);
  CHECK(expand(out) == f);
  bool called = false;
  frame_hex::format_compact(nullptr, 0, [&](const char *, size_t) { called = true; });
  CHECK_FALSE(called);
}

// ---------------------------------------------------------------------------
// The boot capture: compact body, repeats collapsed per direction
// ---------------------------------------------------------------------------

TEST_CASE(boot_capture_collapses_an_identical_repeat_in_the_same_direction) {
  FlightLogBuffer log;
  const std::vector<uint8_t> rx = rx_status_frame();
  log.record_frame(3042, "RX <-", rx.data(), rx.size());
  log.record_frame(9954, "RX <-", rx.data(), rx.size());
  log.record_frame(11956, "RX <-", rx.data(), rx.size());
  log.record_frame(13952, "RX <-", rx.data(), rx.size());

  const std::string dump = dump_of(log);
  CHECK(dump.find("[+03.042s] RX <- [160B] F4F50140970100FE 01x4 ") != std::string::npos);  // the first one is whole
  CHECK(dump.find("[+09.954s] RX <- [160B] =prev x2\r\n") != std::string::npos);
  CHECK(dump.find("[+11.956s] RX <- [160B] =prev x3\r\n") != std::string::npos);
  CHECK(dump.find("[+13.952s] RX <- [160B] =prev x4\r\n") != std::string::npos);
  CHECK_EQ(count_of(dump, "F4F50140970100FE"), 1u);  // the frame itself is stored exactly once
}

TEST_CASE(boot_capture_keeps_tx_and_rx_independent_and_a_changed_frame_starts_over) {
  FlightLogBuffer log;
  const std::vector<uint8_t> tx = {0xF4, 0xF5, 0x00, 0x40, 0x0C, 0x66, 0x00};
  std::vector<uint8_t> rx = rx_status_frame();
  log.record_frame(1000, "TX ->", tx.data(), tx.size());
  log.record_frame(1100, "RX <-", rx.data(), rx.size());
  log.record_frame(3000, "TX ->", tx.data(), tx.size());   // TX repeat: the RX frame in between does not break it
  log.record_frame(3100, "RX <-", rx.data(), rx.size());   // RX repeat
  rx[10] ^= 0x01;                                          // one changed byte: a different frame
  log.record_frame(5100, "RX <-", rx.data(), rx.size());
  log.record_frame(7100, "RX <-", rx.data(), rx.size());   // repeat of the changed frame: back to x2

  const std::string dump = dump_of(log);
  CHECK(dump.find("[+03.000s] TX -> [07B] =prev x2\r\n") != std::string::npos);
  CHECK(dump.find("[+03.100s] RX <- [160B] =prev x2\r\n") != std::string::npos);
  CHECK(dump.find("[+05.100s] RX <- [160B] F4F5") != std::string::npos);       // whole again
  CHECK(dump.find("[+07.100s] RX <- [160B] =prev x2\r\n") != std::string::npos);
}

TEST_CASE(boot_capture_compares_the_bytes_and_the_real_length) {
  FlightLogBuffer log;
  std::vector<uint8_t> a(300, 0x11);  // clamped to 256 shown bytes
  for (size_t i = 0; i < a.size(); i++) {
    a[i] = static_cast<uint8_t>(i % 2 == 0 ? 0x11 : 0x22);
  }
  std::vector<uint8_t> b(a.begin(), a.begin() + 256);  // the same 256 first bytes, but a 256-byte frame
  log.record_frame(1000, "RX <-", a.data(), a.size());
  log.record_frame(2000, "RX <-", b.data(), b.size());   // not a repeat: another length
  log.record_frame(3000, "RX <-", b.data(), b.size());   // now it is

  const std::string dump = dump_of(log);
  CHECK(dump.find("[+02.000s] RX <- [256B] 1122") != std::string::npos);
  CHECK(dump.find("[+03.000s] RX <- [256B] =prev x2\r\n") != std::string::npos);
}

TEST_CASE(boot_capture_clear_forgets_the_remembered_frames) {
  FlightLogBuffer log;
  const std::vector<uint8_t> f = {0x01, 0x02, 0x03, 0x04, 0x05};
  log.record_frame(1000, "RX <-", f.data(), f.size());
  log.clear();
  log.record_frame(2000, "RX <-", f.data(), f.size());
  const std::string dump = dump_of(log);
  CHECK(dump.find("[+02.000s] RX <- [05B] 0102030405\r\n") != std::string::npos);  // whole, not `=prev`
  CHECK(dump.find("=prev") == std::string::npos);
}

TEST_CASE(boot_capture_unknown_direction_is_never_collapsed) {
  FlightLogBuffer log;
  const std::vector<uint8_t> f = {0xAA, 0xBB, 0xCC};
  log.record_frame(1000, nullptr, f.data(), f.size());
  log.record_frame(2000, nullptr, f.data(), f.size());
  log.record_frame(3000, "??", f.data(), f.size());
  const std::string dump = dump_of(log);
  CHECK_EQ(count_of(dump, "AABBCC"), 3u);
  CHECK(dump.find("=prev") == std::string::npos);
}

TEST_CASE(boot_capture_repeat_counter_saturates_instead_of_growing_the_line) {
  FlightLogBuffer log;
  const std::vector<uint8_t> f = {0x01, 0x02};
  for (int i = 0; i < 10005; i++) {
    log.record_frame(1000, "TX ->", f.data(), f.size());
    if (log.is_boot_frozen()) {
      break;  // the 8 KB capture sealed first: fine, the counter is bounded either way
    }
  }
  const std::string dump = dump_of(log);
  CHECK(dump.find("=prev x10000") == std::string::npos);  // never beyond 9999
}

TEST_CASE(boot_capture_covers_the_whole_time_window_with_room_to_spare) {
  // The field case: a 21-byte TX poll and the 160-byte RX status frame every 2 s. With the spaced format this sealed the 8 KB
  // capture after about 25 s; compact + collapsed it stays far below the memory limit for the whole time window
  // (flight_log::BOOT_FREEZE_TIME_MS), so the TIME limit is the one that freezes the capture, not the memory.
  FlightLogBuffer log;
  const std::vector<uint8_t> tx = {0xF4, 0xF5, 0x00, 0x40, 0x0C, 0x00, 0x00, 0x01, 0x01, 0xFE, 0x01,
                                   0x00, 0x00, 0x66, 0x00, 0x00, 0x00, 0x01, 0xB3, 0xF4, 0xFB};
  const std::vector<uint8_t> rx = rx_status_frame();
  for (uint32_t t = 2000; t < flight_log::BOOT_FREEZE_TIME_MS; t += 2000) {
    log.record_frame(t, "TX ->", tx.data(), tx.size());
    log.record_frame(t + 220, "RX <-", rx.data(), rx.size());
  }
  CHECK_FALSE(log.is_boot_frozen());
  // about 4.4 KB for 59 cycles (two whole frames, then about 73 bytes per cycle); the spaced format needs 595 bytes per cycle
  CHECK(log.get_boot_bytes_used() < flight_log::BOOT_LOG_BUFFER_SIZE / 2 + 1024);
  const std::string dump = dump_of(log);
  CHECK(dump.find("CAPACITY REACHED") == std::string::npos);
}
