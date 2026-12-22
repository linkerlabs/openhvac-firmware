# 4. Updates and rollback

> **In one minute.** The flash holds two firmware slots. A new image is written to the idle slot, boots on probation, and is
> sealed only after it proves itself (30 s, and Wi-Fi proof). A reset before the seal makes the bootloader return to the old
> slot. Wi-Fi credentials and the Home Assistant key live in NVS and are never touched.

## The path of an update

```mermaid
flowchart LR
    push["OTA upload<br/>(HA, hotspot page)"] --> idle["idle slot written"]
    idle --> trial["boot on probation<br/>30 s"]
    trial -->|gates pass| seal["sealed VALID"]
    trial -->|reset or gates fail| back["bootloader returns<br/>to the old slot"]
```

- **Gates.** Loop latency (the peak comes from the core's `LoopProfile`), heap, stack and, once the image is on trial, a Wi-Fi gate that extends the probation to 300 s when no router can be reached ([`indepth/system_lifecycle_and_ota.md`](indepth/system_lifecycle_and_ota.md)).
- **Firmware history.** One NVS key records the image the unit last handled, so Home Assistant learns what changed (`device_boot.kind`) and a rollback is reported exactly once ([`indepth/system_lifecycle_and_ota.md`](indepth/system_lifecycle_and_ota.md) §3.5).
- **OTA lock.** Once the unit has an API key, plain uploads are refused; encrypted OTA and the hotspot page remain.
- **Recipes.** Model-specific UART settings (line inversion) are a 32-byte NVS record applied on top of the compiled brand profile ([`indepth/hvac_bus_monitor_and_recipes.md`](indepth/hvac_bus_monitor_and_recipes.md)).
- **Partitions, sizes and what survives** are in [`indepth/storage_and_partitions.md`](indepth/storage_and_partitions.md); version rules in [`reference/versioning-philosophy.md`](reference/versioning-philosophy.md).

## Testing it

The OTA bench cases and expected events are in [`indepth/ota_bench_cases.md`](indepth/ota_bench_cases.md); the method is in [How we test](https://github.com/LinkerLabs/openhvac/blob/main/docs/testing.md).

---

**Back:** [3. Boot, lifecycle and Safe Recovery](03-boot-lifecycle-and-safe-recovery.md)  ·  **Next:** [5. Security and the setup hotspot](05-security-and-setup.md)  ·  [Map](README.md)
