# Known Findings (open)

> One register of code-level findings that are still open. Fixed ones are removed; their story is in git history.
> Product-level open items are in [`../10-quality-and-open-items.md`](../10-quality-and-open-items.md).

Severity: **M** correctness or security hygiene, **L** cleanliness or latent.

| ID | Sev | Area | Finding |
| :---: | :---: | :--- | :--- |
| F-02 | M | Identity, power | The result of `FactoryCalibration::execute_self_calibration` is discarded; the power monitor never uses a calibrated divider, and the header comment about a `factory_cal` write is stale |
| F-04 | L | Identity | An unknown, newer board revision borrows the last known pin map. Fix before a new revision exists |
| F-05 | L | Bus | `BusState::PROTOCOL_MISMATCH` is unreachable: `set_protocol_mismatch()` has no caller |
| F-06 | L | Docs | `AGENTS.md` still mentions an `openhvac_nvs:` block; board identity comes from substitutions |
| F-12 | L | OTA | `SystemLifecycle` and `OtaSlotManager` both write rollback fields; one `condemn_trial()` should own it |
| F-13 | L | OTA | `rollback_count` and `boot_count` are per power session (RTC), not lifetime |
| F-16 | L | Identity | `HardwareIdentity` allocates (`std::string`); fixed buffers would match the rest of the code |
| F-18 | L | Telemetry | Log and status lines gated during the boot-log replay are counted, not replayed |
| F-19 | L | Telemetry | The boot capture is RAM only; `FlightLogBuffer` formats timestamps with `float` |
| F-20 | L | UART | Sandbox redirect counters are in no telemetry slice; the protected pin lists are hard-coded |
| F-22 | L | Storage | The 60 KB `reserved` partition is unused |
| F-23 | L | Tests | No host tests for `ProvisioningGuard`, `TelemetryStreamer`, the lwIP socket layer or the Noise adapter |
| F-26 | L | Layout | `modules/` is not split along the platform / HVAC boundary |
| F-27 | M | Build | `openhvac_core/__init__.py` patches ESPHome's component loader; an ESPHome upgrade can break it |
| F-41 | L | OTA | `record_fail_reset_code` and `arm_trial` claim an invalid RTC store only partially (pinned by `test_rtc_state_store`) |
| F-42 | L | Build | The YAML build guards read the package files, not ESPHome's merged configuration; there is no stack-frame size check |

## Rules that came out of fixed findings

- OTA changes are board-tested only after **two OTAs**: onto the new firmware and from it.
- Code in an ESPHome callback (OTA, API, Wi-Fi, IDF event task) states its stack budget; no local over a few hundred bytes.
- Read only headers and descriptors from flash; `esp_image_verify` only in plain loop context, once per boot.
- The firmware history is one NVS `u64` SHA (`fw_history/last_sha`): no record versioning, CRC or legacy loader.
- The console has one writer (the logger) and is flushed before every restart.
