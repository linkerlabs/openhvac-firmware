#pragma once

#include <cstddef>
#include <cstdint>

namespace esphome {
namespace openhvac_core {

// ==============================================================================
// Wi-Fi gate of the OTA probation
// ==============================================================================
// Why: an image that cannot reach the network can never be updated again (the dongle has no USB), but "no Wi-Fi at the
// probation ceiling" is not always the firmware's fault: the router may be off, or the user changed the Wi-Fi password.
// The gate looks at what the radio SAW (scan results ESPHome already gathers) and the last disconnect reason, and
// decides: commit, condemn, or keep waiting. It is a pure function; the evidence is collected by WifiGateObserver.
//
//   connected                                            -> CONNECTED            commit (the other gates must pass)
//   own SSID visible, last reason = wrong-password class -> CREDENTIALS_CHANGED  commit (same NVS credentials as the old
//                                                                                 firmware: not this firmware's fault)
//   own SSID visible, no connection, any other reason    -> CANNOT_ASSOCIATE     condemn (roll back)
//   own SSID not visible, other APs visible              -> ROUTER_ABSENT        commit (the radio works, the router is down)
//   no STA credentials, setup hotspot up, OTA gate passes -> SETUP_AP_OK          commit (the image was uploaded through
//                                                                                 the hotspot: the radio is proven)
//   no APs seen at all / driver not up / own SSID unknown -> NO_EVIDENCE         stay on trial: no commit, no condemn
//                                                           (also: no credentials and the hotspot is NOT up)
//
// The CREDENTIALS_CHANGED / ROUTER_ABSENT / CANNOT_ASSOCIATE verdicts only act at the extended probation ceiling
// (ota_constants::EXTENDED_PROBATION_MAX_MS); a connection and SETUP_AP_OK commit as early as the other gates allow.
enum class WifiGateVerdict : uint8_t {
  NO_EVIDENCE = 0,
  CONNECTED,
  CREDENTIALS_CHANGED,
  CANNOT_ASSOCIATE,
  ROUTER_ABSENT,
  SETUP_AP_OK,
};

// What the radio has shown so far. Plain data: the observer fills it, the pure gate reads it.
struct WifiGateEvidence {
  bool connected{false};         // station connected (or association proven earlier this boot)
  bool driver_ok{true};          // the Wi-Fi component exists and is not failed
  bool own_ssid_known{false};    // the configured station SSID is known (credentials exist)
  bool scan_seen{false};         // at least one scan finished since boot
  bool own_ssid_seen{false};     // the latest scan listed the configured SSID
  uint16_t ap_count{0};          // APs listed by the latest scan (all SSIDs)
  uint8_t last_reason{0};        // last WIFI_EVENT_STA_DISCONNECTED reason code (0 = none yet)
  bool sta_provisioned{true};    // station credentials exist (a non-empty STA SSID is configured or saved)
  bool ap_active{false};         // the ESPHome setup hotspot (`wifi: ap:`) is up (WiFiComponent::is_ap_active())
  bool ota_transport_ok{false};  // gate 1: the OTA component is registered and not failed (filled by the qualifier)
};

// IDF wifi_err_reason_t values that mean "the credentials were refused": WIFI_REASON_AUTH_FAIL (202),
// WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT (15), WIFI_REASON_HANDSHAKE_TIMEOUT (204). Numeric on purpose: the pure code builds
// on the host without ESP-IDF headers.
bool is_wrong_password_reason(uint8_t reason);

WifiGateVerdict evaluate_wifi_gate(const WifiGateEvidence &evidence);

// Wire / console names: "no_evidence", "connected", "credentials_changed", "wifi_cannot_associate", "router_absent", "setup_ap_ok".
const char *wifi_gate_verdict_to_str(WifiGateVerdict verdict);

// True for the verdicts that may seal the image although the station is not connected (at the probation ceiling).
bool wifi_gate_allows_commit(WifiGateVerdict verdict);

// Collects the evidence. On the device it listens to ESPHome's scan results and to the IDF disconnect event; on the host
// tests feed it directly. All members are static: one radio, one set of evidence.
class WifiGateObserver {
 public:
  // Subscribes (idempotent). Returns true once every subscription is in place; the caller retries until then.
  static bool install();

  // Evidence feeders (device callbacks and tests).
  static void note_scan(uint16_t ap_count, bool own_ssid_seen, bool own_ssid_known);
  static void note_disconnect(uint8_t reason);
  static void note_driver_ok(bool ok);
  static void note_setup_ap(bool sta_provisioned, bool ap_active);  // host tests; the device reads the component live

  // Snapshot for the gate; `connected` is supplied by the caller (it owns the connection state).
  static WifiGateEvidence snapshot(bool connected);

  static void reset();  // tests
};

}  // namespace openhvac_core
}  // namespace esphome
