# Fail-safe: what was proven on a board

> **In one minute.** We put images on a real board whose HVAC library hangs on purpose, and checked that the unit stays on the
> network and can be repaired over the air. It does. How it works is in [chapter 3](../03-boot-lifecycle-and-safe-recovery.md);
> the fault library is in [its spec](../indepth/fault_library_and_injection.md).

First run on 2026-12-11. The hang, restart, power-cycle and rescue tests were repeated on `0.1.0-rc.2` on 2026-12-13.

| Test | What happened | Result |
| :--- | :--- | :--- |
| Library hangs 5 s after boot | Three watchdog resets, then Safe Recovery at about 30 s. The library is off, Wi-Fi is up, no more resets | pass |
| Library hangs 3 minutes after boot | Three resets about 3 minutes apart, then Safe Recovery | pass |
| Library hangs inside a timer | Same as the first test: the library's timers are stopped too | pass |
| Restart from Home Assistant in Safe Recovery | The library is switched on again; it still hangs, so Safe Recovery returns | pass |
| Power cycle in Safe Recovery | Same as a restart | pass |
| Encrypted update from Safe Recovery | A good image is accepted, passes its trial and runs normally | pass |
| Library hangs once every 10 minutes | The unit restarts each time and never enters Safe Recovery | known gap, accepted |

## Not proven

- Uploading an image through the setup hotspot while in Safe Recovery.
- A long run of the current image. The longest real-world runs used earlier images.
- A real Mitsubishi unit. The tests use a simulated air conditioner and a fault library in place of the real one.
- A library that is slow but never blocks for 5 seconds is not detected at all.
