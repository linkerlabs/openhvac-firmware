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
