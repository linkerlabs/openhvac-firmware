# 10. Quality and open items

> **In one minute.** What is known to be wrong, what was decided but not built, and what the next hand-offs are. The detailed
> findings register is [`indepth/architecture_audit_status.md`](indepth/architecture_audit_status.md).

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
| RS-485 board (Rev 1.1, SP3485, direction on `IO15`) | designed, not built; the firmware does not drive the pin and keeps the HVAC bus off on a board with the flag |
| UART Rev 1.1 board | designed, not built; its pins are in the board table and the line inversion is coded, but untested, so the HVAC bus stays off ([Rev 1.1](reference/hardware_rev1_1.md)) |
| eFuse identity burned at the factory | firmware reads layout 3; first board burned and read back on 2026-12-24 (Rev 1.0) |
| Stack-frame check and a release gate on the rollback bench | see [`indepth/build_guards.md`](indepth/build_guards.md) |

## Hand-offs to the Home Assistant side

- **HVAC bus off on a refused board:** the board reports `bus_status` `boot_grace` for as long as it runs, so Home Assistant cannot tell it from
  a board that is still starting. The reason is only in the boot banner. A value of its own is proposed.
- **`ota_rejected` with `wrong_model`:** in the contract; Home Assistant has no text for it yet.

Also open: `hvac_disabled` on `safe_recovery_entered` and the unavailable climate in Safe Recovery (the board already reports both; what Home Assistant shows is not verified from here), and the brand-free device naming.

## Not yet verified on hardware

The line inversion plan and the list of hardware flags in the boot banner (both 2026-12-24), a long run of the current image, an upload through the setup hotspot in Safe Recovery, and a key reset from the hotspot page. What the
fail-safe tests did show is in [`reference/fail_safe_results.md`](reference/fail_safe_results.md).

Never recorded as run on a board: setup state and `factory_reset` scope `setup`, the reset refusals, and the transient heap of
`device_boot`. No Mitsubishi image has run on a real Mitsubishi unit, and no DIY unit on a real air conditioner.

## Known limitations

What the firmware cannot do, with cause and workaround (for example a unit staying on a far access point): [`reference/known_limitations.md`](reference/known_limitations.md).

---

**Back:** [9. Build, test and bench](09-build-test-and-bench.md)  ·  [Map](README.md)
