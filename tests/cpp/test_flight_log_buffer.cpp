#include "framework/test_framework.h"
#include "modules/telemetry/flight_log_buffer.h"
#include "modules/telemetry/diag_server.h"
#include <cstring>
#include <string>

namespace openhvac_test {
const std::string &get_diag_sent_text();
void clear_diag_capture();
void set_diag_client_connected(esphome::openhvac_core::DiagServer &server, bool connected);
}

using namespace esphome::openhvac_core;

TEST_CASE(flight_log_initial_state) {
  FlightLogBuffer log;
  CHECK_EQ(log.get_boot_bytes_used(), 0u);
  CHECK_FALSE(log.is_boot_frozen());
}

TEST_CASE(flight_log_boot_freeze_on_timestamp) {
  FlightLogBuffer log;

  // Cold boot window: timestamp 5 s (well below BOOT_FREEZE_TIME_MS)
  log.record(5000, "UART", "Initial sync byte 0xFC received", 32);
  CHECK(log.get_boot_bytes_used() > 0u);
  CHECK_FALSE(log.is_boot_frozen());

  size_t boot_len_at_5s = log.get_boot_bytes_used();

  // At the time limit: freeze threshold reached
  log.record(flight_log::BOOT_FREEZE_TIME_MS, "WIFI", "Associated to AP successfully", 30);
  CHECK(log.is_boot_frozen());

  // After the time limit: subsequent records do NOT alter frozen boot zone
  size_t frozen_boot_len = log.get_boot_bytes_used();
  CHECK(frozen_boot_len >= boot_len_at_5s);

  log.record(40000, "CLIMATE", "Target temperature changed to 22C", 34);
  CHECK_EQ(log.get_boot_bytes_used(), frozen_boot_len);
}

TEST_CASE(flight_log_shaved_uart_formatting) {
  FlightLogBuffer log;

  // 1. ESPHome bracket-prefixed log message (should preserve clean UART layout without duplicate tags)
  const char *esphome_msg = "[I][ac_hi:257]: Capabilities parsed (42B): heat=1 eco=1";
  log.record(812, "ac_hi", esphome_msg, strlen(esphome_msg));

  // 2. Raw unformatted log message
  const char *raw_msg = "Dispatched trial started event";
  log.record(1500, "openhvac.events", raw_msg, strlen(raw_msg));

  DiagServer diag;
  openhvac_test::clear_diag_capture();
  openhvac_test::set_diag_client_connected(diag, true);
  log.dump_to(diag);

  const std::string &dump = openhvac_test::get_diag_sent_text();
  CHECK_FALSE(dump.empty());

  // Verify shaved UART line: timestamp + exact message, no duplicate tag or [HVAC-LIB] boilerplate
  CHECK(dump.find("[+00.812s] [I][ac_hi:257]: Capabilities parsed") != std::string::npos);
  CHECK(dump.find("[HVAC-LIB]") == std::string::npos);
  CHECK(dump.find("(ac_hi) [I][ac_hi") == std::string::npos);

  // Verify raw message line retains tag identifier
  CHECK(dump.find("[+01.500s] [openhvac.events] Dispatched trial started event") != std::string::npos);
}

TEST_CASE(flight_log_capacity_saturation_and_seal) {
  FlightLogBuffer log;

  // Add 150 entries (~70 bytes each -> ~10,500 bytes, exceeding 8192 byte buffer)
  for (int i = 0; i < 150; i++) {
    char msg[80];
    snprintf(msg, sizeof(msg), "[I][hvac:%03d]: Diagnostic startup telemetry record frame sequence %d", i, i);
    log.record(1000 + i * 100, "hvac", msg, strlen(msg));
  }

  // Boot zone must be saturated at or near capacity, but never exceed BOOT_LOG_BUFFER_SIZE
  CHECK(log.get_boot_bytes_used() <= flight_log::BOOT_LOG_BUFFER_SIZE);
  CHECK(log.get_boot_bytes_used() > 7500u);
  CHECK(log.is_boot_frozen());

  // Dump to mock DiagServer
  DiagServer diag;
  openhvac_test::clear_diag_capture();
  openhvac_test::set_diag_client_connected(diag, true);
  log.dump_to(diag);

  const std::string &dump = openhvac_test::get_diag_sent_text();
  CHECK_FALSE(dump.empty());
  CHECK(dump.find("--- BOOT HVAC LOG CAPTURE") != std::string::npos);
  // Verify clean capacity seal sentinel is present
  CHECK(dump.find("[BOOT LOG SEALED: CAPACITY REACHED]") != std::string::npos);
}

TEST_CASE(flight_log_clear_resets_zones) {
  FlightLogBuffer log;
  log.record(1000, "INIT", "System starting up", 19);
  CHECK(log.get_boot_bytes_used() > 0u);

  log.clear();
  CHECK_EQ(log.get_boot_bytes_used(), 0u);
  CHECK_FALSE(log.is_boot_frozen());
}

TEST_CASE(flight_log_disconnected_diag_server_suppression) {
  FlightLogBuffer log;
  log.record(1000, "INIT", "System starting up", 19);

  DiagServer diag;
  openhvac_test::clear_diag_capture();
  openhvac_test::set_diag_client_connected(diag, false);  // Client disconnected

  log.dump_to(diag);
  CHECK(openhvac_test::get_diag_sent_text().empty());
}

TEST_CASE(flight_log_record_bus_frame) {
  FlightLogBuffer log;
  uint8_t tx_data[] = {0xF4, 0xF5, 0x00, 0x40, 0x0C};
  uint8_t rx_data[] = {0xF4, 0xF5, 0x01, 0x40, 0x49};

  log.record_frame(1000, "TX ->", tx_data, sizeof(tx_data));
  log.record_frame(1050, "RX <-", rx_data, sizeof(rx_data));

  DiagServer diag;
  openhvac_test::clear_diag_capture();
  openhvac_test::set_diag_client_connected(diag, true);
  log.dump_to(diag);

  const std::string &dump = openhvac_test::get_diag_sent_text();
  // Boot capture only: compact hex, no spaces between bytes (the live log keeps the spaced format)
  CHECK(dump.find("[+01.000s] TX -> [05B] F4F500400C\r\n") != std::string::npos);
  CHECK(dump.find("[+01.050s] RX <- [05B] F4F5014049\r\n") != std::string::npos);
}

TEST_CASE(flight_log_record_bus_frame_keeps_long_frames_whole) {
  // Final validation audit 2026-11-30 (A2): the boot capture cut an 82-byte Hisense frame to about 77 bytes.
  FlightLogBuffer log;
  uint8_t frame[82];
  for (size_t i = 0; i < sizeof(frame); i++) {
    frame[i] = static_cast<uint8_t>(i);
  }
  uint8_t big[256];
  for (size_t i = 0; i < sizeof(big); i++) {
    big[i] = static_cast<uint8_t>(0xFF - (i % 200));
  }
  log.record_frame(2935, "RX <-", frame, sizeof(frame));
  log.record_frame(3000, "RX <-", big, sizeof(big));

  DiagServer diag;
  openhvac_test::clear_diag_capture();
  openhvac_test::set_diag_client_connected(diag, true);
  log.dump_to(diag);

  const std::string &dump = openhvac_test::get_diag_sent_text();
  const size_t line = dump.find("[+02.935s] RX <- [82B] ");
  CHECK(line != std::string::npos);
  const size_t eol = dump.find("\r\n", line);
  const std::string hex = dump.substr(line + std::string("[+02.935s] RX <- [82B] ").size(), eol - line - std::string("[+02.935s] RX <- [82B] ").size());
  CHECK_EQ(hex.size(), 82u * 2u);                       // every byte: two digits, no separator (no run in this frame)
  CHECK(hex.rfind("51") == hex.size() - 2);             // the last byte (0x51 = 81) is there
  const size_t line2 = dump.find("[+03.000s] RX <- [256B] ");
  CHECK(line2 != std::string::npos);
  const size_t eol2 = dump.find("\r\n", line2);
  const std::string hex2 = dump.substr(line2 + std::string("[+03.000s] RX <- [256B] ").size(), eol2 - line2 - std::string("[+03.000s] RX <- [256B] ").size());
  CHECK_EQ(hex2.size(), 256u * 2u);                     // the clamp is 256 bytes, same as the live path
}

TEST_CASE(flight_log_record_bus_frame_clamps_above_256_bytes) {
  FlightLogBuffer log;
  uint8_t huge[300];
  for (size_t i = 0; i < sizeof(huge); i++) {
    huge[i] = static_cast<uint8_t>(i % 2 == 0 ? 0xAB : 0xCD);  // no runs, so every shown byte costs two characters
  }
  log.record_frame(1000, "RX <-", huge, sizeof(huge));
  DiagServer diag;
  openhvac_test::clear_diag_capture();
  openhvac_test::set_diag_client_connected(diag, true);
  log.dump_to(diag);
  const std::string &dump = openhvac_test::get_diag_sent_text();
  const size_t line = dump.find("[+01.000s] RX <- [300B] ");  // the header carries the real length
  CHECK(line != std::string::npos);
  const size_t eol = dump.find("\r\n", line);
  const size_t hex_start = dump.find("B] ", line) + 3;
  CHECK_EQ(eol - hex_start, 256u * 2u);                 // 300 bytes in, 256 shown
}

TEST_CASE(flight_log_record_bus_frame_freeze_after_the_time_limit) {
  FlightLogBuffer log;
  uint8_t data[] = {0x01, 0x02, 0x03};

  // A frame recorded after the time limit must trigger the freeze and not be recorded
  log.record_frame(flight_log::BOOT_FREEZE_TIME_MS + 1000, "TX ->", data, sizeof(data));
  CHECK(log.is_boot_frozen());
  CHECK_EQ(log.get_boot_bytes_used(), 0u);
}

TEST_CASE(flight_log_preformatted_line_detection) {
  const char plain[] = "[I][openhvac.health:476]: ok";
  const char colored[] = "\033[0;32m[I][openhvac.health:476]: ok";
  const char raw[] = "Initial sync byte 0xFC received";
  const char bare_escape[] = "\033[0;32m";
  CHECK(is_preformatted_log_line(plain, sizeof(plain) - 1));
  CHECK(is_preformatted_log_line(colored, sizeof(colored) - 1));
  CHECK_FALSE(is_preformatted_log_line(raw, sizeof(raw) - 1));
  CHECK_FALSE(is_preformatted_log_line(bare_escape, sizeof(bare_escape) - 1));
  CHECK_FALSE(is_preformatted_log_line(plain, 0));
}

TEST_CASE(flight_log_colored_esphome_line_not_double_tagged) {
  FlightLogBuffer log;
  const char msg[] = "\033[0;32m[I][openhvac.health:476]: rail ok";
  log.record(1000, "openhvac.health", msg, sizeof(msg) - 1);
  std::string boot(log.get_boot_buffer(), log.get_boot_bytes_used());
  CHECK(boot.find("[openhvac.health] ") == std::string::npos);
  CHECK(boot.find("[I][openhvac.health:476]: rail ok") != std::string::npos);
}
