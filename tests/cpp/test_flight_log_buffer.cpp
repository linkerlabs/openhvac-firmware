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
  CHECK_EQ(log.get_rolling_bytes_used(), 0u);
  CHECK_FALSE(log.is_boot_frozen());
}

TEST_CASE(flight_log_boot_freeze_on_timestamp) {
  FlightLogBuffer log;

  // Cold boot window: timestamp 5s (< 30s)
  log.record(5000, "UART", "Initial sync byte 0xFC received", 32);
  CHECK(log.get_boot_bytes_used() > 0u);
  CHECK(log.get_rolling_bytes_used() > 0u);
  CHECK_FALSE(log.is_boot_frozen());

  size_t boot_len_at_5s = log.get_boot_bytes_used();

  // At 35s: freeze threshold reached
  log.record(35000, "WIFI", "Associated to AP successfully", 30);
  CHECK(log.is_boot_frozen());

  // After 35s: subsequent records do NOT alter frozen boot zone
  size_t frozen_boot_len = log.get_boot_bytes_used();
  CHECK(frozen_boot_len >= boot_len_at_5s);

  log.record(40000, "CLIMATE", "Target temperature changed to 22C", 34);
  CHECK_EQ(log.get_boot_bytes_used(), frozen_boot_len);
  CHECK(log.get_rolling_bytes_used() > frozen_boot_len);
}

TEST_CASE(flight_log_rolling_fifo_wrap_around) {
  FlightLogBuffer log;

  // Add 100 entries (~60 bytes each -> ~6000 bytes, exceeding 2048 byte rolling buffer)
  for (int i = 0; i < 100; i++) {
    char msg[64];
    snprintf(msg, sizeof(msg), "Frame payload sequence %d with some padding text", i);
    log.record(35000 + i * 100, "HVAC", msg, strlen(msg));
  }

  // Rolling zone must be saturated at or near capacity, but never exceed buffer size
  CHECK(log.get_rolling_bytes_used() <= flight_log::ROLLING_LOG_BUFFER_SIZE);
  CHECK(log.get_rolling_bytes_used() > 1500u);

  // Dump to mock DiagServer
  DiagServer diag;
  openhvac_test::clear_diag_capture();
  openhvac_test::set_diag_client_connected(diag, true);
  log.dump_to(diag);

  const std::string &dump = openhvac_test::get_diag_sent_text();
  CHECK_FALSE(dump.empty());
  CHECK(dump.find("--- RECENT HVAC FLIGHT LOG") != std::string::npos);
  // Verify recent frames are present in the FIFO dump
  CHECK(dump.find("Frame payload sequence 99") != std::string::npos);
}

TEST_CASE(flight_log_clear_resets_zones) {
  FlightLogBuffer log;
  log.record(1000, "INIT", "System starting up", 19);
  CHECK(log.get_boot_bytes_used() > 0u);

  log.clear();
  CHECK_EQ(log.get_boot_bytes_used(), 0u);
  CHECK_EQ(log.get_rolling_bytes_used(), 0u);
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
