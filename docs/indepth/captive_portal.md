# Module Specification: Captive Portal

> The Wi-Fi onboarding page served from the device's fallback access point. Follows [`MODULE_TEMPLATE.md`](MODULE_TEMPLATE.md).
> This is a vendored copy of ESPHome's `captive_portal` component with a custom page; it does not depend on `openhvac_core`.

---

## 1. Domain Identity & Bounded Context

| Attribute | Specification |
| :--- | :--- |
| **Component** | `components/captive_portal/` (`CaptivePortal`, ESP-IDF DNS server) |
| **UI source** | `components/captive_portal/web/index.html` (about 900 lines, one self-contained page) |
| **Generated header** | `components/captive_portal/captive_index.h` (gzip bytes in PROGMEM, do not edit) |
| **Packer** | `toolchain/pack_portal.py`, called by `toolchain/composer.py` when the HTML is newer than the header |
| **Preview** | `docs/mockups/captive_portal_preview.html` |
| **Enabled in** | `yaml/services/common.yaml` (`captive_portal: compression: gzip`, `wifi: ap:`) |
| **Tests** | None |

### 1.1 Purpose and Boundaries

When the device cannot join a network it starts an access point (`"OpenHVAC <MAC6> Setup"`, e.g. `OpenHVAC 92C2D4 Setup`: the YAML base `${friendly_name} Setup` plus the board's MAC suffix, `apply_setup_ap_name()`). A phone that connects is
redirected to the portal, which lists nearby networks and saves the chosen credentials. The component:

- **Owns:** the AP-mode DNS catch-all, the page, `/config.json` (device and scan data), `/wifisave` (credential save) and `/resetkey` (removes the API security key).
- **Delegates:** Wi-Fi scanning and credential persistence to ESPHome's `wifi` component; the HTTP server to
  `web_server_base`; OTA to the `web_server` OTA platform. Port 80 listens only while the access point is up.
- **Does not:** touch HVAC, identity, lifecycle or telemetry state.

---

## 2. Behavior

```mermaid
stateDiagram-v2
    [*] --> AP_MODE : no Wi-Fi, fallback AP up
    AP_MODE --> STATION : credentials saved and joined (end() stops DNS and the web server)
    STATION --> AP_MODE : network lost, fallback AP up again (start() restarts both)
    state AP_MODE {
        [*] --> CatchAll
        CatchAll : every GET is served the portal, DNS answers with the AP address
    }
    state STATION {
        [*] --> Closed
        Closed : nothing listens on port 80
    }
```

| Route | Method | Result |
| :--- | :--- | :--- |
| `/config.json` | GET | MAC, name, connection state, IP, SSID, RSSI and the scan list (SSIDs escaped, auth flag) |
| `/wifisave` (form body `ssid`, `psk`) | POST | Bounds-checks the credentials (SSID 1-32 bytes, PSK at most 64, else 400), defers `save_wifi_sta()` to the main loop and returns a "Connecting" page |
| `/wifisave` | GET | Never saves. Served the portal page (captive-portal probe) |
| `/resetkey` (form body `confirm=RESET`) | POST | Removes the API key only (Wi-Fi and HVAC settings stay), deferred to the main loop; the OTA lock and the diagnostic port follow without a restart. 403 unless the connection came through the hotspot (addressed to the hotspot address, from its /24), 400 without the confirmation, 409 without a key. `/config.json` carries `keyed`; the page shows the control only then. It also carries `ap_locked`, `brand`, `fw` and `hw` for the status block (never a password or a key). Scanned network names are inserted as text, never as markup. Anyone who can join the hotspot can use it (they can also upload firmware there) |
| anything else | GET | The portal page |

The route decision is a pure function (`decide_portal_route` in `components/captive_portal/portal_logic.h`) so it is host-tested. On ESP-IDF, `AsyncWebServerRequest::arg()` reads the url-encoded POST body first (`web_server_idf.cpp`: `request_post_handler` stores the body, `search_query_sources` searches it before the URL query), and bodies over `CONFIG_HTTPD_MAX_REQ_HDR_LEN` (1024 bytes) are refused before they are read.

All routes exist only while the access point is up (the route function also refuses everything otherwise). On the home network there is no page, no `/wifisave` and no `/update`: Wi-Fi is changed on the setup hotspot.

---

## 3. Constraints

| Constraint | Value |
| :--- | :--- |
| **Sockets** | 1 UDP (DNS) plus 3 TCP reserved by `socket.consume_sockets` |
| **Page size** | gzip in flash (the header is about 43 KB of source text) |
| **Threading** | HTTP handlers run on the web server task; flash writes are deferred to the main loop |
| **Heap** | Scan response is streamed, with a fixed escape buffer per SSID |

---

## 4. Maintenance Workflow

1. Edit `components/captive_portal/web/index.html` (preview with `docs/mockups/captive_portal_preview.html`).
2. Build: the composer repacks automatically; or run `python toolchain/pack_portal.py`.
3. Commit both the HTML and the regenerated `captive_index.h` so a clean checkout builds without the packer.

---

## 5. Known Gaps

Fixed in the pre-release hardening pass (F-21):

- **Credentials no longer travel in the URL.** The form posts `application/x-www-form-urlencoded` to `/wifisave`;
  `GET /wifisave` never saves. Browser history, proxies and HTTP logs no longer see the passphrase.
- **Host tests exist** (`tests/cpp/test_captive_portal.cpp`): route gate (POST only for `/wifisave` and `/resetkey`, nothing without the
  hotspot), credential bounds and JSON escaping of `"`, `\` and control characters. `/config.json` now escapes the
  device name and the connected SSID as well, not only the scan results.
- **The packer minifier is a string-aware scanner**, not regexes. `//`, `/*` and `<!--` inside JS strings, template
  literals and URLs survive (`tests/test_pack_portal.py`). JS regex literals are still not recognised; keep them out of
  the page.

Remaining:

- **The password is logged** via `LOG_SECRET`, which masks it unless secret logging is enabled in the build.
- **The portal is plain HTTP** on the setup hotspot (WPA2 on units with a password block in `factory_data`, open
  otherwise), so the POST body is still readable by anyone on the same Wi-Fi segment. This is inherent to a captive portal; POST only removes the URL and log exposure.
