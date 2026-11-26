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

When the device cannot join a network it starts an access point (`"<friendly_name> Setup"`). A phone that connects is
redirected to the portal, which lists nearby networks and saves the chosen credentials. The component:

- **Owns:** the AP-mode DNS catch-all, the page, `/config.json` (device and scan data) and `/wifisave` (credential save).
- **Delegates:** Wi-Fi scanning and credential persistence to ESPHome's `wifi` component; the HTTP server to
  `web_server_base`; OTA to the web server.
- **Does not:** touch HVAC, identity, lifecycle or telemetry state.

---

## 2. Behavior

```mermaid
stateDiagram-v2
    [*] --> AP_MODE : no Wi-Fi, fallback AP up
    AP_MODE --> STATION : credentials saved and joined (end() stops DNS, web server stays up)
    state AP_MODE {
        [*] --> CatchAll
        CatchAll : every GET is served the portal, DNS answers with the AP address
    }
    state STATION {
        [*] --> Limited
        Limited : only /, /index.html, /config.json, /wifisave
    }
```

| Route | Method | Result |
| :--- | :--- | :--- |
| `/config.json` | GET | MAC, name, connection state, IP, SSID, RSSI and the scan list (SSIDs escaped, auth flag) |
| `/wifisave?ssid=...&psk=...` | GET | Defers `save_wifi_sta()` to the main loop and returns a "Connecting" page |
| anything else | GET | The portal page (AP mode), or only `/` and `/index.html` in station mode |

Station mode keeps the page reachable on port 80 so a configured device can still be re-pointed to another network.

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

- **Credentials travel in a GET query string** (`/wifisave?ssid=...&psk=...`). That matches upstream ESPHome and the AP is
  a local, short-lived network, but a POST would keep the passphrase out of URLs and logs.
- **The password is logged** via `LOG_SECRET`, which masks it unless secret logging is enabled in the build.
- **No tests.** The route logic is thin, but a host test for the `/config.json` escaping and the AP/station URL gate
  would protect the page contract; the packer's minifier (regex-based) especially needs a round-trip test.
- **Packer minifier is regex-based.** Comment stripping and whitespace collapse can corrupt JavaScript that contains
  `//` or `<!--` inside strings. Keep such literals out of the page, or switch to a parser-based minifier.
