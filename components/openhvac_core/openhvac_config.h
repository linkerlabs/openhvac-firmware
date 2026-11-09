#pragma once

#include <cstdint>
#include <cstddef>

namespace esphome {
namespace openhvac_core {

// ==============================================================================
// Network & Protocol Port Definitions
// ==============================================================================
namespace ports {
static constexpr uint16_t ESPHOME_API = 6053;      // ESPHome Native API (Client control plane)
static constexpr uint16_t ESPHOME_OTA = 3232;      // ESPHome Native OTA v2 (Supervisor flasher)
static constexpr uint16_t DIAG_STREAM = 8888;      // Live Diagnostic Bus Sniffer
static constexpr uint16_t HTTP_SERVER = 80;        // Web Server & Offline Captive Portal

static constexpr const char *ESPHOME_API_STR = "6053";
static constexpr const char *DIAG_STREAM_STR = "8888";
static constexpr const char *ESPHOME_OTA_STR = "3232";
}  // namespace ports

// ==============================================================================
// mDNS Service & Protocol Identifiers
// ==============================================================================
namespace mdns {
static constexpr const char *SERVICE_LINKERLABS = "_linkerlabs";
static constexpr const char *SERVICE_OPENHVAC   = "_openhvac";
static constexpr const char *PROTO_TCP          = "_tcp";

// RFC 6763 Compliant TXT Keys (Standard: keys SHOULD be <= 9 printable ASCII chars)
namespace txt {
static constexpr const char *MAC         = "mac";
static constexpr const char *MODEL       = "model";
static constexpr const char *HW_REV      = "hw_rev";
static constexpr const char *HW_SKU      = "hw_sku";
static constexpr const char *BRAND       = "brand";
static constexpr const char *VERSION     = "version";
static constexpr const char *SLOT        = "slot";
static constexpr const char *ACTIVE_SLOT = "active_slot";  // Legacy backward-compatibility alias
static constexpr const char *SHA         = "sha";
static constexpr const char *API_PORT    = "api_port";
static constexpr const char *DIAG_PORT   = "diag_port";
}  // namespace txt
}  // namespace mdns

// ==============================================================================
// System Watchdogs, Timeouts & Cadences (Milliseconds)
// ==============================================================================
namespace timeouts {
static constexpr uint32_t DIAG_STREAM_WATCHDOG_MS  = 10000;  // 10s TCP sniffer inactivity watchdog
static constexpr uint32_t PERIODIC_HEALTH_DUMP_MS  = 10000;  // 10s health telemetry cadence
static constexpr uint32_t BUS_SILENT_THRESHOLD_MS  = 20000;  // 20s bus inactivity cable alert
static constexpr uint32_t POLARITY_GRACE_PERIOD_MS = 10000;  // 10s boot grace before polarity fault
static constexpr uint32_t BOOT_HANDSHAKE_GRACE_MS  = 30000;  // 30s cold boot grace for initial HVAC bootstrap
}  // namespace timeouts

// ==============================================================================
// Buffer Sizing Constants (Bytes)
// ==============================================================================
namespace buffers {
static constexpr size_t BOOT_TOKEN_LEN   = 256;
static constexpr size_t MACHINE_TOKEN_LEN = 256;
static constexpr size_t SHA256_HEX_LEN   = 65;
static constexpr size_t SHORT_SHA_LEN    = 9;
static constexpr size_t MAC_STR_LEN      = 18;
static constexpr size_t HW_BATCH_STR_LEN = 16;
}  // namespace buffers

}  // namespace openhvac_core
}  // namespace esphome
