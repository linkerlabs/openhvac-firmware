#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include "modules/telemetry/diag_server.h"

namespace openhvac_test {

// Capture of everything the code under test sent to the (mock) diagnostic client
void clear_diag_capture();
const std::string &get_diag_sent_text();
const std::vector<uint8_t> &get_diag_sent_bytes();
void set_diag_client_connected(esphome::openhvac_core::DiagServer &server, bool connected);

// Bytes sent while DiagServer::set_reliable_send(true) was active (connect-time text)
size_t get_diag_reliable_bytes();
// Number of kick_watchdog() calls since the last clear
size_t get_diag_watchdog_kicks();

// Scripted socket behavior for send_chunk_nonblocking():
//   max_accept_per_call: bytes accepted per call (SIZE_MAX = all). 0 emulates a full TCP window.
//   fatal: next call fails like a reset connection (returns -1 and drops the session).
void set_diag_chunk_behavior(size_t max_accept_per_call, bool fatal = false);

}  // namespace openhvac_test
