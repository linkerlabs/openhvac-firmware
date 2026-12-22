# 10. Quality and open items

> **In one minute.** What is known to be wrong, what was decided but not built, and what the next hand-offs are. The detailed
> findings register is [`indepth/architecture_audit_status.md`](indepth/architecture_audit_status.md); the working log is
> [`../checkpoint.md`](../checkpoint.md).

## Decided, not built

| Item | State |
| :--- | :--- |
| Windowed crash count (for example 3 in 30 minutes) | later option; today three in a row, forgiven after 5 minutes of uptime |
| Naming the component that hung (step 3b) | optional; needs `get_current_component()` and the ESP-IDF task-watchdog hook |
| Retire `safe_recovery_cleared` end to end | firmware no longer sends it; the contract entry, the latch and the dispatcher method remain until Home Assistant agrees |
| Intermittent hangs | accepted residual gap |

## Planned, not built

| Item | State |
| :--- | :--- |
| RS-485 board (Rev 1.1, SP3485, direction on `IO15`) | designed, not built; the firmware does not drive the pin, the flag is stored only |
| UART Rev 1.1 board | designed, not built; the firmware profile does not match the design yet ([hardware](reference/hardware.md)) |
| eFuse identity burned at the factory | firmware reads layout 2; no board has been burned |
| Stack-frame check and a release gate on the rollback bench | see [`indepth/build_guards.md`](indepth/build_guards.md) |

## Hand-offs to the Home Assistant side

`hvac_disabled` on `safe_recovery_entered` and the unavailable climate in Safe Recovery (the board already reports both; what Home Assistant shows is not verified from here), and the brand-free device naming.

## Not yet verified on hardware

The new `OpenHVAC <MAC6> Setup` name actually broadcasting; the periodic-hang case (T8) and a long soak beyond the 11-minute check; the cleanup refactors after 2026-12-11 were checked by a boot and an OTA trial on the bench board only.

Never recorded as run on a board: setup state and `factory_reset` scope `setup`, the reset refusals, and the transient heap of
`device_boot`. The full list before the testers is in [`../checkpoint.md`](../checkpoint.md).

## Known limitations

What the firmware cannot do, with cause and workaround (for example a unit staying on a far access point): [`reference/known_limitations.md`](reference/known_limitations.md).

---

**Back:** [9. Build, test and bench](09-build-test-and-bench.md)  ·  [Map](README.md)
