# Known limitations

> Things the firmware does not do, or does only partly, because of the hardware, ESPHome or ESP-IDF, or a trade-off that was
> accepted. A limitation is not a bug waiting for a fix: it has a cause outside our code or a decision behind it, and a way to
> live with it. Bugs and unfinished work are in [chapter 10](../10-quality-and-open-items.md); symptoms to look up are in
> [troubleshooting](../guides/troubleshooting.md).

Each entry has the same shape: **Symptom**, **Cause**, **What the firmware does**, **Workaround**, **Status**, **Details**.
When a limitation is removed, delete its entry; history belongs to git.

---

## L1. A unit can stay on a far access point

*Added 2026-12-21.*

| | |
| :--- | :--- |
| **Symptom** | With two or more access points on one SSID, a unit reports about -90 dBm although a much closer AP exists. After the router is restarted it connects again at about -50 dBm. |
| **Cause** | An ESP32 station does not roam on its own: it stays on the AP it joined until the link drops. Images up to and including `hisense/v0.1.0-rc.2` also set ESPHome's `fast_connect: true`. That option skips the scan, tries the BSSID and channel saved at the last successful connect first (in flash, so it survives a power cycle) and otherwise takes the first AP that answers. The far AP therefore kept being chosen on every reboot and reconnect. A router restart drops every client and clears that choice. |
| **What the firmware does** | `fast_connect` is no longer set, so every connect scans and tries the strongest AP of the SSID first. ESPHome's `post_connect_roaming` (default on) then looks for a same-SSID AP that is at least 10 dB stronger, up to 3 times at 5 minute intervals after a connect, and switches to it. The API connection drops briefly during the switch. |
| **What is still limited** | Roaming stops after those 3 checks, so a signal that degrades later is not corrected until the next reconnect. It does nothing on a hidden SSID. A connect takes a few seconds longer than with `fast_connect` (not measured yet). |
| **Workaround** | Restart the unit (the next connect scans and picks the strongest AP), or give each AP its own SSID. A router with 802.11k/v support does not help today: `enable_btm` and `enable_rrm` are off. |
| **Status** | Fixed in the source on 2026-12-21; **not yet checked on a board**, and the units flashed with an earlier image still have the behaviour. If boards still sit on a far AP after days, the planned step is an hourly `wifi.roam` action while the RSSI is below about -80 dBm. |
| **Details** | [`../indepth/system_lifecycle_and_ota.md`](../indepth/system_lifecycle_and_ota.md) section 3.6, "Access point choice and roaming" (also lists what is unverified: roaming scan against the 300 s Wi-Fi gate, connect time, the factory test tooling's `Starting fast_connect` marker). |

---

The entries below come from a search of upstream issues on 2026-12-22, checked against the versions and settings we build with.
"Read" means found in reports and source code; none of them was reproduced on our boards.

## L2. "Turn on" does not bring back the last mode

*Added 2026-12-22, read.*

| | |
| :--- | :--- |
| **Symptom** | A plain "turn on" (voice, automation, `climate.turn_on`) starts Mitsubishi, Daikin and Panasonic units in heat/cool (auto) and Hisense in **heat**, whatever mode was used last, also in summer. |
| **Cause** | Home Assistant has no "last mode" for ESPHome climates: it sends the first of heat/cool, heat, cool that the unit offers. |
| **What the firmware does** | The Hisense driver's **Memory** switch is hidden, because it replaces *any* mode chosen while the unit is off with the last one, so choosing heat can start cooling. Images built before this change, including `hisense/v0.1.0-rc.2`, still show it: leave it off there. |
| **Workaround** | Set the mode instead of turning on: `climate.set_hvac_mode` with `cool` or `heat`. |
| **Status** | Open upstream: [home-assistant/core#192205](https://github.com/home-assistant/core/issues/192205), [esphome-daikin-s21#210](https://github.com/asund/esphome-daikin-s21/issues/210). |

## L3. Some Mitsubishi units switch themselves off after "auto"

*Added 2026-12-22, read.*

| | |
| :--- | :--- |
| **Symptom** | The unit is off, auto is selected, it starts, moves the vanes and switches off after a few seconds. Home Assistant keeps showing auto. |
| **Cause** | Reported on an MSZ-FX09NL with an MXZ multi-zone outdoor unit. The original remote does the same, so it looks like the unit's own behaviour. |
| **What the firmware does** | Nothing. |
| **Workaround** | Start in heat or cool, then change to auto. |
| **Status** | Open: [MitsubishiCN105ESPHome#812](https://github.com/MitsubishiCN105ESPHome/MitsubishiCN105ESPHome/issues/812). With L2, a plain "turn on" can trigger it. |

## L4. Ducted Mitsubishi units switch off when their function settings are read

*Added 2026-12-22, read.*

| | |
| :--- | :--- |
| **Symptom** | A ducted unit (reported on PVA, PEAD and SEZ) switches off a few seconds after a connect or at each settings read. |
| **Cause** | Reading or writing the installer function settings makes these units switch off. |
| **What the firmware does** | It does not use the driver's `hardware_settings` option, so our images do not do this. |
| **Workaround** | In your own build, leave `hardware_settings` out, or use a driver version with `restore_state_after_functions: true`. |
| **Status** | Avoided. Fixed in the driver after our pinned version ([#784](https://github.com/MitsubishiCN105ESPHome/MitsubishiCN105ESPHome/issues/784)). |

## L5. A roaming scan may interrupt the connection

*Added 2026-12-22, read.*

| | |
| :--- | :--- |
| **Symptom** | With a weak signal, a unit goes unavailable for two to three minutes, up to three times in the first quarter of an hour after connecting, without a restart. |
| **Cause** | Not known. One user of ESPHome 2026.10.2 traced it to `post_connect_roaming`, the scan L1 relies on. The ESPHome developers ran 15 forced scans at a strong signal without a disconnect. |
| **What the firmware does** | Keeps the scan on: staying on a far access point (L1) is worse. Wi-Fi power saving is off. |
| **Workaround** | In your own build, `post_connect_roaming: false`. |
| **Status** | Open: [esphome#22350](https://github.com/esphome/esphome/issues/22350). To watch in the soak. |

## L6. Wi-Fi networks the unit cannot join

*Added 2026-12-22, from the hardware and the ESPHome settings.*

| | |
| :--- | :--- |
| **Symptom** | The network is missing from the list in the setup page, or the unit never connects although the password is right. |
| **Cause** | The ESP32 has 2.4 GHz only. ESPHome's default also refuses networks older than WPA2 (open, WEP, WPA). |
| **What the firmware does** | Accepts WPA2 and WPA3. |
| **Workaround** | Enable 2.4 GHz with WPA2, or WPA2/WPA3 mixed. If a mesh system keeps refusing the unit, users report that switching off fast roaming (802.11r) for that network can help; this is not confirmed. |
| **Status** | By design. |

## L7. A Mitsubishi unit that never answers

*Added 2026-12-22, read.*

| | |
| :--- | :--- |
| **Symptom** | The cable is right, but not one byte comes back, while the same adapter works on another Mitsubishi unit. |
| **Cause** | Not known. Reported on an MSZ-GA71VA. |
| **What the firmware does** | Reports the cable as disconnected. |
| **Workaround** | For self-built boards, users report that 10 kOhm pull-up resistors on the data lines, and on some older units 9600 baud, made them answer. |
| **Status** | Open: [MitsubishiCN105ESPHome#774](https://github.com/MitsubishiCN105ESPHome/MitsubishiCN105ESPHome/issues/774). |

## L8. Experimental brands

*Added 2026-12-22, read. These drivers are not in a published release.*

| Brand | Known problem |
| :--- | :--- |
| Midea | When several settings change at once (a scene), only the first is sent and the rest are lost without a message ([MideaUART#47](https://github.com/dudanov/MideaUART/issues/47)). Apply them one by one |
| Panasonic (CN-CNT) | Noise or echo bytes before a reply make the driver drop the whole reply; the unit never becomes ready ([esphome-panasonic-ac#203](https://github.com/DomiStyle/esphome-panasonic-ac/issues/203)) |
| Daikin | A temperature limit set in the unit itself makes the target jump back to that limit ([esphome-daikin-s21#218](https://github.com/asund/esphome-daikin-s21/issues/218)). Raise the limit with the remote |
