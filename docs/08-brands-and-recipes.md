# 8. Brands, recipes and third-party libraries

> **In one minute.** A brand is a YAML file that selects an HVAC library and its UART profile. Production brands are Mitsubishi
> (`cn105`, no release published yet) and Hisense (`ac_hi`, RS485, a pre-release test image); Daikin, Midea and Panasonic are experimental. The core wraps every library the same way:
> sandboxed UART, disable-on-crash, and a slim fault library for testing the wrapper.

- **Add a brand:** [`guides/adding-brands.md`](guides/adding-brands.md). **Tested units and wiring:** the [compatibility matrix](https://github.com/LinkerLabs/openhvac/blob/main/docs/compatibility.md) in the `openhvac` repository.
- **Recipes** (model-specific line inversion): [`indepth/hvac_bus_monitor_and_recipes.md`](indepth/hvac_bus_monitor_and_recipes.md).
- **UART sandbox** (a library cannot grab the console UART): [`indepth/uart_sandbox.md`](indepth/uart_sandbox.md); upstream background in [`reference/upstream_cn105_uart0_collision.md`](reference/upstream_cn105_uart0_collision.md).
- **The fault library** ([spec](indepth/fault_library_and_injection.md); `components/openhvac_fault_climate/`, `yaml/fault/hvac_fault.yaml`): a climate that hangs on command (early, late, timer, periodic) to exercise Safe Recovery without a real air conditioner. Test images only; never released.
- **Pinned library versions** are recorded in [`../checkpoint_safe.md`](../checkpoint_safe.md); the YAML pins those commits.

---

**Back:** [7. Hardware and factory](07-hardware-and-factory.md)  ·  **Next:** [9. Build, test and bench](09-build-test-and-bench.md)  ·  [Map](README.md)
