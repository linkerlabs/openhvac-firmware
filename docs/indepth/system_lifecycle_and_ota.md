# Module Specification: System Lifecycle & Dual-OTA Rollback

> `SystemLifecycle`, `OtaSlotManager`, `BootQualifier`, `PartitionInspector`, the RTC store and `SystemEvaluator`.
>  Partition layout: [`storage_and_partitions.md`](storage_and_partitions.md).
> User-visible events: [`events_and_status_led.md`](events_and_status_led.md).
> Build-time guards that protect the update and recovery paths of the USB-less dongle: [`build_guards.md`](build_guards.md).

---

## 1. Domain Identity & Bounded Context

| Attribute | Specification |
| :--- | :--- |
| **Module Names** | `SystemLifecycle`, `OtaSlotManager`, `BootQualifier`, `PartitionInspector`, `RtcStateStore` (owner of `SystemRtcStore`), `SystemEvaluator` |
| **Source Directory** | `components/openhvac_core/modules/lifecycle/` |
| **Domain Scope** | Boot supervision, OTA trial and rollback, crash-loop recovery, health verdicts |
| **Mediator Accessors** | `core.lifecycle()`, `core.ota()` |
| **Primary Consumers** | `OpenHVACCore`, `EventDispatcher` (callbacks), `TelemetryDispatcher` (`ota`, `system`, `live` slices), YAML services (`rollback_boot_slot`) |
| **Tests** | `test_system_lifecycle.cpp`, `test_ota_rollback.cpp`, `test_ota_multi_boot.cpp`, `test_ota_hardening.cpp` (Wi-Fi gate, seal on OTA start, swap refusal, rollback delivery), `test_system_evaluator.cpp` |

### 1.1 Architectural Purpose

A device installed behind an air conditioner cannot be power-cycled by hand, so a bad update must be undone without
help. The design rests on three ideas:

1. **Trial, then commit.** A newly installed image runs in *probation*. It is committed only after it proves itself;
   otherwise the bootloader rolls back to the previous slot.
2. **Router-independent proof.** Qualification checks memory, scheduler health and ESPHome readiness. A home router
   that is down must not condemn a good image, but a device that never reaches Wi-Fi must not stay orphaned either.
3. **Recovery without hopping.** A crash loop on an already-committed image enters *Safe Recovery* on the same slot
   (peripheral polling bypassed, OTA still reachable). It does not switch partitions.

### 1.2 Boundary Guardrails

- **Strictly owns**
  - The unified RTC record (`SystemRtcStore`), reached only through `RtcStateStore`: boot, brownout and unstable-reboot counters, trial latch, rollback alert, hand-over notes.
  - Probation timing, qualification verdicts and the rollback decision.
  - Inspection of the inactive slot and the guarded slot swap.
  - The pure verdict functions that turn raw state into `verified/verifying/rolled_back/degraded`.
- **Strictly delegated / out of bounds**
  - Wi-Fi association and Diag server startup: `OpenHVACCore::handle_wifi_association()`. `SystemLifecycle` only stores the result (`record_wifi_connected`).
  - Emitting Home Assistant events: `EventDispatcher` via callbacks.
  - Writing OTA images: ESPHome's OTA component; this module only decides whether to boot or revert.
  - Brownout electrical analysis: `PowerMonitor`.

---

## 2. Architecture & State Model

### 2.1 Component Architecture

```mermaid
classDiagram
    class SystemLifecycle {
        -LifecycleState state_
        -OtaBootState ota_state_
        +setup(led, mode) RadioMode
        +init()
        +loop(now, hw_safe, wifi, max_loop_ms)
        +poll_runtime(...)
        +is_safe_recovery() bool
        +is_ota_trial() bool
    }
    class OtaSlotManager {
        <<slot inspection, rollback decision, qualification, swap>>
        +commit_stable_slot() bool
        +detect_rollback() RollbackDetectionResult
        +is_running_image_on_trial() bool
        +swap_refusal_reason() const char*
        +execute_safe_slot_swap() bool
        +install_ota_guard(reject_sink, started_sink)
        +inspect_inactive_slot()
    }
    class BootQualifier {
        <<static>>
        +gather_metrics(...)
        +register_ota_component(component, port)
    }
    class WifiGateObserver {
        <<static evidence>>
        +install()
        +snapshot(connected) WifiGateEvidence
    }
    class PartitionInspector {
        <<static>>
        +inspect_inactive_slot()
    }
    class SystemRtcStore {
        <<RTC_NOINIT, 92 B>>
        magic, firmware_token
        boot_count, unstable_reboot_count
        brownout_count, prev_uptime_sec
        trial_active, fallback_address
        rollback_count, pending_alert
        last_fail_reset_code
        revert_pending, rejection_*
        trial_seen, rollback_counted
    }
    class RtcStateStore {
        <<static facade, the only accessor>>
        +begin_boot()
        +arm_trial() cancel_trial()
        +raise_trial_failure_alert()
        +note_manual_revert() note_rejection()
    }
    class SystemEvaluator {
        <<pure>>
        +evaluate(core) SystemVerdict
    }
    SystemLifecycle --> OtaSlotManager : trial and rollback
    SystemLifecycle --> WifiGateObserver : probation Wi-Fi gate
    BootQualifier --> WifiGateObserver
    SystemLifecycle --> RtcStateStore
    OtaSlotManager --> RtcStateStore
    RtcStateStore --> SystemRtcStore : owns (file-private)
    OtaSlotManager --> BootQualifier
    OtaSlotManager --> PartitionInspector
    SystemEvaluator ..> SystemLifecycle : reads
```

### 2.2 Lifecycle State Machine (`LifecycleState`)

```mermaid
stateDiagram-v2
    [*] --> BOOT_INIT
    BOOT_INIT --> TRIAL_QUALIFYING : image is new / pending verify / trial latch set
    BOOT_INIT --> COMMITTED_STABLE : normal boot of a committed image
    BOOT_INIT --> SAFE_RECOVERY : committed image, 3+ unstable reboots
    BOOT_INIT --> ROLLBACK_TRIGGERED : the bootloader rolled a trial back (RTC alert, or otadata shows a failed other slot)
    TRIAL_QUALIFYING --> COMMITTED_STABLE : qualification passes (30 s connected, or Wi-Fi gate at 300 s)
    TRIAL_QUALIFYING --> COMMITTED_STABLE : an OTA update starts (sealed first, reason ota_started)
    TRIAL_QUALIFYING --> ROLLBACK_TRIGGERED : critical failure, or own SSID visible but unreachable at 300 s
    TRIAL_QUALIFYING --> TRIAL_QUALIFYING : Wi-Fi gate has no evidence at 300 s (waits; a reset rolls back)
    COMMITTED_STABLE --> DEGRADED_OPERATION : hardware not safe
    DEGRADED_OPERATION --> COMMITTED_STABLE : hardware safe again
    SAFE_RECOVERY --> COMMITTED_STABLE : a requested restart, a power cycle or a new image (never by itself)
    ROLLBACK_TRIGGERED --> [*] : terminal (bootloader reboots into the previous slot)
```

Every enumerator is assigned by the FSM (the former `WIFI_CONNECTING`, `HVAC_DISCOVERY` and `PROVISIONING_CHECK` were removed).
`evaluate_lifecycle_state()` is a pure function: `ROLLBACK_TRIGGERED` and `SAFE_RECOVERY` are sticky, an unqualified
trial stays `TRIAL_QUALIFYING`, an unsafe board is `DEGRADED_OPERATION`, otherwise `COMMITTED_STABLE`.

### 2.3 Constants (`openhvac_config.h`, namespace `ota_constants`)

| Constant | Value | Role |
| :--- | :---: | :--- |
| `PROBATION_MS` | 30 000 | Minimum uptime before a trial may be committed |
| `EXTENDED_PROBATION_MAX_MS` | 300 000 | Ceiling for waiting on Wi-Fi during probation |
| `PROBATION_RETRY_INTERVAL_MS` | 5 000 | Re-evaluation throttle after the first 30 s |
| `LOOP_SETTLE_MS` | 5 000 | Boot-burst loop jitter is discarded after this |
| `UNSTABLE_BOOT_THRESHOLD` | 3 | Reboots before Safe Recovery on a committed image (not used for trials: see 3.8) |
| `MAX_LOOP_DELTA_MS` | 250 | Scheduler starvation limit |
| `MIN_FREE_DRAM` / `MIN_LARGEST_BLOCK` / `MIN_STACK_HEADROOM` | 25 600 B / 16 384 B / 1 024 B | Memory gates; measured with `MALLOC_CAP_INTERNAL \| MALLOC_CAP_8BIT` (byte-addressable DRAM only; plain `MALLOC_CAP_INTERNAL` also counts IRAM-only memory that `malloc` cannot use) |

---

## 3. Component Interaction & Mechanics

### 3.1 Qualification Gates (`evaluate_boot_qualification`)

Checked in this order; the first failure is reported. "Critical" failures condemn the slot immediately. The scorecard
printed to the console shows five gates (OTA transport, loop scheduler, internal DRAM, task stack, Wi-Fi link).

| # | Check | Failure reason | Critical |
| :---: | :--- | :--- | :---: |
| 1 | `uptime >= 30 s` | `UPTIME_SUBTHRESHOLD` | no |
| 2 | historical free DRAM `>= 25 600` | `DRAM_STARVATION` | yes |
| 3 | largest free block `>= 16 384` | `DRAM_FRAGMENTATION` | yes |
| 4 | loopTask stack headroom `>= 1 024` | `STACK_HEADROOM_LOW` | yes |
| 5 | max loop delta `< 250 ms` | `SCHEDULER_STARVATION` | yes |
| 6 | **OTA transport**: the ESPHome native OTA component (port 3232) is registered, not marked failed, and application setup is complete | `OTA_COMPONENT_FAILED` | yes |
| 7 | **Wi-Fi link**: connected (or associated once, no injected blackout); at the 300 s ceiling the Wi-Fi gate decides (3.6) | `WIFI_COMPONENT_FAILED` (waiting) / `WIFI_CANNOT_ASSOCIATE` (own SSID visible but unreachable) | no / yes |

**OTA transport.** The generated code hands the native OTA component to the core (`OpenHVACCore::set_ota_component`,
called from `components/openhvac_core/__init__.py`, which also fails validation when `ota: - platform: esphome` is
missing). `ESPHomeOTAComponent::setup()` creates, binds and listens on the server socket and calls `mark_failed()` on any
failure (`ota_esphome.cpp`, `server_failed_`), so "registered, not failed, setup complete" means the update path is
alive; the socket itself is not probed (a loopback connect would start an OTA handshake). The former test (ESPHome setup
complete and no error LED) never looked at OTA and misfired on Wi-Fi or API outages, which also raise the error flag.

A non-critical failure keeps the device in extended probation: it is re-evaluated every 5 s until it passes or the
300 s ceiling is reached; at the ceiling the Wi-Fi gate (3.6) commits, condemns, or keeps waiting.

### 3.2 Scenario Flows

**A. Normal OTA (maiden flight)**

```mermaid
sequenceDiagram
    autonumber
    participant HA as Home Assistant / OTA
    participant ESP as ESPHome OTA
    participant LC as SystemLifecycle
    participant OTA as OtaSlotManager
    participant EV as EventDispatcher

    HA->>ESP: upload image to inactive slot
    ESP->>ESP: reboot into new slot (image state NEW / PENDING_VERIFY)
    LC->>LC: init(): fresh firmware token, trial detected
    LC->>EV: trial_started
    loop each tick, after 30 s uptime
        LC->>OTA: process_trial_qualification(metrics)
    end
    OTA->>OTA: all gates pass: commit_stable_slot()
    OTA->>OTA: esp_ota_mark_app_valid_cancel_rollback(), unstable counter = 0
    LC->>EV: flash_stability_sealed
```

**B. Router offline during probation**: gates 1-6 pass, gate 7 waits (non-critical). The device stays in
`TRIAL_QUALIFYING`, retrying every 5 s. When Wi-Fi associates the slot is committed. At 300 s the Wi-Fi gate (3.6) decides
from what the radio saw: router absent or credentials changed commit, an unreachable own SSID rolls back, no evidence waits.

**C. Reset during probation (strict rollback)**: the bootloader marks a `PENDING_VERIFY` image `ABORTED` on the very first
reset of any kind (panic, watchdog, power cut, manual reset) and boots the previous slot, so a trial image never gets a
second boot and there is no crash counter for trials. The surviving image detects the rollback in
`detect_rollback(image_is_new)`: with an RTC alert (the trial image condemned itself and wrote its reason) the reason is that
verdict, without one it is `reset_during_trial`. The `ota_rollback` event fires and the RTC alert is cleared only when the
event was delivered (3.8).
The otadata state "running VALID, other slot INVALID/ABORTED" is persistent (it stays true on every later boot until the next
OTA), so it is accepted only when the RTC alert is pending **or** the firmware history says the running image is new
(`accept_rollback_signal()`); without that gate every later boot re-reported the rollback.

**Safe Recovery at a glance (single source; the paragraphs below give the detail):**

| | |
| :--- | :--- |
| Enters when | 3 crash-class resets (panic, INT_WDT, TASK_WDT, WDT, CPU lockup, unknown) on a committed image, each counted by `RtcStateStore`; the count is forgiven only after 5 minutes of running with Wi-Fi proof (`UNSTABLE_CLEAR_MS`) |
| Who acts | `SystemLifecycle` decides (`is_safe_recovery()`); `OpenHVACCore::setup()` acts: marks the HVAC component failed, skips the bus monitor and the diagnostic server, forces Wi-Fi on |
| Disabled | the HVAC library (no `setup`, `loop`, `update`, timers; a Home Assistant command still reaches its `control()`, which only queues) |
| Still working | Wi-Fi, the setup hotspot, the native OTA port (a fixed image can be pushed), events to Home Assistant |
| Leaves by | a requested restart (`SystemLifecycle::rearm_hvac_library()`), a power cycle (RTC is lost), or a new image (OTA or serial flash). Never by itself |
| Reported as | `safe_recovery_entered` (with `hvac_disabled: true`), console `[OPENHVAC:RECOVERY]`. `safe_recovery_cleared` is legacy: the type and its latch remain for older units and Home Assistant, nothing emits it |
| Proven on a board | early, late and timer hangs, restart, OTA rescue, power cycle ([results](../reference/fail_safe_results.md)) |

**D. Crash loop on a committed image**: 3 or more unstable reboots with no trial. Only crash-class resets count
(`is_unstable_reset(reason)`: `ESP_RST_PANIC`, `INT_WDT`, `TASK_WDT`, `WDT`, `CPU_LOCKUP`, and `UNKNOWN` so a crash that left no
reason cannot hide a boot loop). Planned reboots (`ESP_RST_SW`: OTA reboot, HA restart button, `App.safe_reboot()`, slot swap),
power-on, external reset, deep sleep and the electrical causes (brownout, power glitch) never count, so a healthy device
cannot be pushed into Safe Recovery by restarts. The counter is cleared at the probation commit, at an OTA start,
and after 5 minutes of stable runtime with Wi-Fi proof (`UNSTABLE_CLEAR_MS`; 300 s, not 30 s, so a library that hangs 3 minutes after boot still accumulates; never cleared this way while in `SAFE_RECOVERY`). A requested restart (`on_safe_shutdown`, `on_shutdown`, factory-reset restart) also clears it (`SystemLifecycle::rearm_hvac_library()`); a slot swap or probation rollback does not. State becomes `SAFE_RECOVERY`:
`OpenHVACCore` skips the bus monitor and diagnostic server, Wi-Fi is forced on (`RECOVERY_OVERRIDE`), and the OTA
path stays open so a fixed image can be pushed. **The HVAC library is disabled** (`OpenHVACCore::setup()` calls `mark_failed()` on the climate component, so ESPHome skips its `setup`, `loop`, `update` and timers; HA commands still reach its `control()`, which only queues). Recovery no longer clears itself: it ends with a requested restart (re-arms the library), a power cycle (RTC lost) or a new image (OTA or serial flash). The `safe_recovery_cleared` event is no longer sent (the callback API remains, never fired). `safe_recovery_entered` carries `hvac_disabled: true`. Board results: `checkpoint_safe.md`.

**E. Manual swap (`rollback_boot_slot` service)**: `OpenHVACCore::request_slot_swap()` first asks
`swap_refusal_reason()` (3.7). If allowed, `execute_safe_slot_swap()` arms the trial latch with the current slot as
fallback, calls `esp_ota_set_boot_partition`, waits 200 ms and restarts. The swapped-to image then runs as a trial like
any other.

**F. OTA started during the trial**: the running image is sealed first (3.7). **G. Swap during the trial**: refused (3.7).
**H. Wi-Fi absent or changed at the 300 s ceiling**: see the Wi-Fi gate (3.6).

### 3.3 Inactive Slot Inspection (`PartitionInspector`)

`inspect_inactive_slot()` is **headers only**: it reads the otadata state, the ESP-IDF app descriptor and the
80-byte OpenHVAC descriptor, and never hashes the image. "Read only what we need": a full `esp_image_verify` (segments plus
SHA-256 over about 1 MB) stalled the main loop for 280 ms on the board, once per boot, 30 s after Wi-Fi. The status
`bootable` therefore means "OpenHVAC headers valid and otadata not `ABORTED` / `INVALID`", **not** a full verification.
The one place where a full verification matters is the slot swap, and there ESP-IDF does it itself:
`esp_ota_set_boot_partition()` runs `image_validate(partition, ESP_IMAGE_VERIFY)` first and returns
`ESP_ERR_OTA_VALIDATE_FAILED` for a damaged image (IDF 5.5.6 `components/app_update/esp_ota_ops.c:617-623`); the swap
logs that failure and cancels the trial latch, so no second verification is coded. The stall now happens on a swap only,
where the device reboots anyway.

The steps stop at the first failure, recording `rejection_reason`:

1. Resolve the other OTA slot. None found: reject.
2. Image state `INVALID` or `ABORTED`: **condemned**, never safe to boot (the headers are still read below).
3. Read the ESP-IDF app descriptor (version, date, project name, ELF SHA). No app descriptor magic
   (`ESP_ERR_NOT_FOUND`: never written or erased): `is_empty`, reason `Empty / unwritten slot`.
4. Project name must be the canonical or the legacy OpenHVAC project name.
5. Read the OpenHVAC descriptor at the fixed offset `0x120`: exactly 80 bytes, no scanning and no large buffer. The build
   toolchain fails any build whose `.ota.bin` has no valid descriptor there (`toolchain/binary_inspector.py`
   `verify_fixed_offset_descriptor`, called from `stage_brand_artifacts`). The verdict is the pure function `evaluate_descriptor_verdict(descriptor_or_null, found_brand_out)`:
   - **No descriptor: rejected** (`is_safe_to_boot=false`, reason `No OpenHVAC descriptor`, code `no_descriptor`).
     Recovery for non-OpenHVAC images is by cable only: factory tooling, or wires soldered to the test pads (no USB port).
   - Descriptor present: accepted, whatever the HVAC brand. OpenHVAC is a universal multi-brand dongle, so a
     different-brand image (for example Mitsubishi firmware on a board that ran Hisense) is safe to boot and switching
     brand is a supported operation over every path. `is_official` is set and `found_brand` records the trimmed brand
     text (the 16-byte field is trimmed of space padding and never read past its 16 bytes) for logs and events only.
6. **Image model:** the descriptor's `hw_family` must be the board's product model (1 = `OH`, the only family). Another
   model, an unknown family number, or a board whose own model is unknown: rejected (reason
   `Image is for another product model`, code `wrong_model`).
7. All checks passed: `is_safe_to_boot`.

Structural failures (steps 2 to 5) carry the code `invalid_image`. Only non-OpenHVAC images (no descriptor, wrong
project name) and corrupt images are rejected; the brand never is. A recipe stored under another brand is ignored
after a switch (see `hvac_bus_monitor_and_recipes.md`).

#### Guard on the normal update paths (`OtaSlotManager::install_ota_guard`)

Manual `rollback_boot_slot` is not the only way a new image becomes the boot target. ESPHome's native OTA (port 3232,
what Home Assistant uses) and `web_server` OTA both call `esp_ota_set_boot_partition()` inside the backend `end()` and
never consult the inspector. `OpenHVACCore::setup()` therefore registers a listener on ESPHome's global OTA callback
(`ota::get_global_ota_callback()->add_global_state_listener`, enabled with `USE_OTA_STATE_LISTENER` from
`components/openhvac_core/__init__.py`). The same listener also handles `OTA_STARTED` (3.7). On `OTA_COMPLETED`:

1. Re-inspect the slot that was just written (`inspect_inactive_slot_after_ota()`, the same headers-only inspection,
   not kept as the boot's result). It does not call `esp_image_verify`: ESPHome's `IDFOTABackend::end()` calls `esp_ota_end()` (checksum / SHA,
   `ESP_ERR_OTA_VALIDATE_FAILED` on failure) and only then `esp_ota_set_boot_partition()`, so the image is already known
   to be intact when `OTA_COMPLETED` arrives. Only the app descriptor (project name) and the 80-byte OpenHVAC descriptor are
   read. The guard therefore rejects exactly three things: no OpenHVAC descriptor, a different project and an image for
   another product model (`hw_family`). All of this happens after the image was written to the spare slot: a rejected
   update costs the older image that was there.
2. If otadata now selects that slot and the inspection is not safe (`decide_ota_guard`), call
   `esp_ota_set_boot_partition(running)`, erase the first 4 KB of the rejected slot so a later trial rollback cannot
   fall back onto it, print one `fputs` line and dispatch the immediate `ota_rejected` event
   (`reason` is `no_descriptor`, `invalid_image` or `wrong_model`; `found_brand`, `running_brand` are informational).
3. Partition-table or bootloader OTAs leave otadata pointing at the running slot, so they are never reverted.

Timing, from the 2026.10.2 sources: native OTA calls `notify_state_(OTA_COMPLETED)` synchronously on the main loop
after `backend_->end()` and before `delay(100)` and `App.safe_reboot()` (`esphome/ota/ota_esphome.cpp`). `web_server`
OTA calls `notify_state_deferred_(OTA_COMPLETED)` and schedules the reboot with `set_timeout(100)`
(`web_server/ota/ota_web_server.cpp`); the scheduler drains the defer queue before timers, so the listener runs first.
Stack budget: this runs inside ESPHome's OTA handler on the 8 KB loop task with about 4.5 KB of headroom. An earlier
version (4 KB scan buffer on the stack plus `esp_image_verify`) overflowed it on every OTA ("A stack overflow in task
loopTask has been detected"; the old image kept running). The headers-only path keeps a few hundred bytes of stack: the
80-byte OpenHVAC descriptor plus the 256-byte app descriptor on the stack (the image-metadata heap block of the former
full inspection is gone with `esp_image_verify`).

Limits: the OTA client already received a success response, so the device simply comes back on the old firmware;
`ota_rejected` is the signal. The event is sent best effort before the reboot and is lost if the API client is not
connected.

**`OTA_ERROR` -> `ota_failed`.** The same listener also handles `OTA_IN_PROGRESS` (it remembers the last
percentage, because ESPHome reports progress 0.0 together with an error) and `OTA_ERROR`. On an error it builds one
`OtaFailedEvent` (`stage`, `reason`, `[progress_pct]`) from the single error byte ESPHome passes (an `OTAResponseTypes`
value, 2026.10.2 `components/ota/ota_backend.h`) and sends it through the dispatcher as an immediate, fire-and-forget event, plus the
console token `[OPENHVAC:OTA] state=failed stage=... reason=... progress_pct=...`. What the listener can distinguish:
`auth` (wrong password), `prepare` (header, space, partition, type or encryption checks before the first byte), `write`
(flash write error), `verify` (inside `end()`: MD5, signature, downgrade, partition table / bootloader verify), `finish`
(`end()` or table / bootloader update failed) and `unknown` (`0xFF`). There is no separate write-versus-verify notification;
`0xFF` is also what the native OTA reports when the CLIENT stops sending or the socket times out mid-transfer, and what every
web_server upload failure maps to, so a lost connection and an internal error are indistinguishable (the percentage shows how
far it got). The connection usually dies with the transfer, so the live event may never arrive; HA should treat it as
informational and rely on the next `device_boot` / state read. Stack: one ~45-byte event on the loop task inside the OTA handler,
no local buffer beyond the one 224-byte token line. Mapping and test: `modules/lifecycle/ota_failure.h`, `test_lifecycle_tokens.cpp`.

`resolve_inactive_slot_status()` turns the result into `Ready for Swap` (headers valid, not condemned), `Empty / Unwritten`,
`Condemned ...` or the specific rejection text.

#### Once-per-boot inspection and the other-slot record

The inactive slot only changes through an OTA, and an OTA reboots, so `OtaSlotManager::inspect_inactive_slot()` inspects
**once per boot** and keeps the result (the 10 s re-inspection cache is gone). Callers:

| Caller | When | Cost |
| :--- | :--- | :--- |
| `OpenHVACCore::inspect_other_slot` | `setup()`, after `wire_subsystems()` and before `BootReporter::detect_firmware_change()` and the banner | headers only: otadata state, app descriptor, 80-byte OpenHVAC descriptor; no hashing. One `SlotInspectionResult` (~400 B) plus the inspector frame (256 B app descriptor, 80 B OpenHVAC descriptor) on the 8 KB loop task. The elapsed time is logged at every boot (`Other OTA slot inspected (headers only) in N us`); a handful of `esp_partition_read` calls, expected well under a millisecond |
| `detect_firmware_change` | at boot, only when the running image is new to the history (see 3.5) | no flash read of its own any more: `read_other_slot_identity()` reads the boot's kept inspection from the row above |
| `is_swap_ready()`, `execute_safe_slot_swap()`, slot getters | when the user asks; they inspect now if still pending | one headers-only inspection if not done yet; the swap itself then verifies the image inside `esp_ota_set_boot_partition()` |
| OTA-completed guard | after an OTA | headers-only, never cached |

The status is `pending` only before `setup()` has run the inspection, so on the device it is never `pending` once the banner
prints: the banner shows the real `Other Slot` line, `[OPENHVAC:SLOTS]` is one settled line at the end of `setup()` (it is
emitted again only when the kept inspection is overwritten, for example `invalid` after a failed swap verify), and the `history`
slice never reports `prev_status: pending` (Home Assistant can drop its `history` re-poll). The result is exposed as `OtherSlotInfo` (fixed char arrays:
slot label, status `pending | bootable | empty | invalid | condemned`, and brand, version, commit, build time, official flag
when an OpenHVAC descriptor was read) through `PlatformSnapshot::history` into the `history` telemetry subpath and the boot
banner. A condemned slot is still reported with its brand details (its headers are read; it is just never safe to boot): after a
rollback it holds the image that failed, and `device_boot` with `kind=rollback` names it in `from_*`.

### 3.4 RTC Store Semantics

The RTC record is `RTC_NOINIT_ATTR` and file-private to `system_rtc_store.cpp`; **`RtcStateStore` is the only code that touches it**
(`SystemLifecycle`, `OtaSlotManager` and the core call intent-revealing operations such as `begin_boot`, `arm_trial`,
`cancel_trial`, `raise_trial_failure_alert`, `note_manual_revert`, `consume_rejection`; the `magic` validity rule lives in one
place). `OtaSlotManager` keeps no RTC pass-throughs: it is left with slot inspection, `detect_rollback`,
`process_trial_qualification`, `commit_stable_slot` and the swap. The memory
layout is a contract (92 bytes, pinned by `static_assert`s and `test_rtc_state_store`): the RTC survives an OTA, so fields are
only ever appended. It survives software restarts, panics, watchdog resets and brief sags, but it is
**uninitialized after a true power loss**. A magic word guards every read; invalid magic means "fresh boot". A new
firmware identity (first 4 bytes of the app ELF SHA-256) also counts as a fresh image: counters restart (with
`unstable_reboot_count = 0`, or 1 when that boot follows a crash-class reset) while an active trial latch, fallback address and unacknowledged rollback alert are kept.

Consequence: `rollback_count` and `boot_count` are **per power session**, not lifetime totals.

**Rollback counting.** `rollback_count` counts EVERY rollback, whatever caused it, exactly once: the trial image that condemns
itself (gate failure) no longer counts its own rollback; the boot of the OLD image counts it in `OtaSlotManager::detect_rollback()`, from
pure `decide_rollback_signal()`. Evidence: `trial_seen` (RTC flag set by every OTA trial boot and cleared by the commit, the seal for
an OTA, or the rollback detection; it counts only on a boot of a different image, so a trial image rebooting itself is never a rollback),
the otadata state "running VALID, other slot ABORTED / INVALID" for an image the history has not handled (the only evidence left after a
power cut), and the RTC alert. `rollback_counted` carries the count across reboots: a rollback detected again before `device_boot` delivered
it is not counted again; `RtcStateStore::acknowledge_report()` clears it at delivery. A boot that is itself an OTA trial supersedes any older
evidence. A power cut loses the RTC, so the count restarts at 1 for that rollback.

Two hand-over notes also live in the RTC store and survive the image change (the fresh-image branch of
`SystemLifecycle::init` keeps them): `revert_pending` (set to 1 by `execute_safe_slot_swap` just before the reboot; the boot that
applies it turns it into 2 = "applied to this image"; it is kept, so every boot of that image reports `revert`, until `device_boot`
is delivered and `RtcStateStore::clear_manual_revert()` runs; an OTA to another image drops a 2 written by the earlier image) and `rejection_pending` with `rejection_reason` / `rejection_found_brand` (set by the
OTA guard, consumed once at the next boot to re-send `ota_rejected` with `after_reboot: true`).

#### 3.4.1 Restart provenance and boot stages (`restart_diagnostics.{h,cpp}`)

Purpose: a reset that nobody announced (bench: rarely, right after most of the banner, `rst:0xc`, no panic text) explains itself on the NEXT
boot (the bootloader rolls a trial back to the previous image, which prints the facts). Own 32-byte `restart_diag::Record` (own magic `ORDG`, own
version, `static_assert`ed), RTC fast memory only, never flash or NVS. It is NOT a member of `SystemRtcStore` (92-byte contract): both live in one
`RTC_NOINIT` block in `system_rtc_store.cpp`, the `SystemRtcStore` first, so the new data cannot move it across an OTA (a separate `RTC_NOINIT`
variable in another file could be linked before it). Everything except the ESP glue is pure and tested in `test_restart_diagnostics`.

- **Stages** (monotonic within a boot, one RTC write each, skipped when not advancing): `boot_rom` (re-arm), `setup_begin`, `rtc_ready` (after
  `SystemLifecycle::setup`), `slots_inspected`, `banner_started`, `banner_done`, `tokens_done` (after CHANGE / PREV / SLOTS), `first_loop`, `wifi_online`,
  `api_connected` (every `device_boot` build), `stable_30s`. `tick()` from `loop()` also stamps `last_up_ms` at most once per second.
- **Named causes**: `restart_diag::note_requested(Cause)` is called BEFORE every firmware-requested restart: `slot_swap` (`execute_safe_slot_swap`),
  `factory_reset` (scope full, 1 s timeout), `probation_rollback` (before `esp_ota_mark_app_invalid_rollback_and_reboot`), `safe_reboot` and `reboot`
  (ESPHome `App.safe_reboot()` / `App.reboot()` through `on_safe_shutdown` / `on_shutdown`). First note wins. A new restart site must add its line.
- **Unnamed restarts**: a handler registered with `esp_register_shutdown_handler()` at the start of `setup()` runs inside `esp_restart()` on the caller's
  stack. With no cause noted it records up to three caller PCs (`esp_backtrace_get_start` / `esp_backtrace_get_next_frame`, about 80 bytes of stack, no
  printf, heap or logging) and sets `esp_restart_unnamed`. Verified in ESP-IDF 5.5.6: `esp_restart()` runs the handlers (newest first, table of 5, wifi and
  esp_timer use two); the panic handler and the watchdog resets call `esp_restart_noos()` directly and do NOT, so they are told apart by `esp_reset_reason()`.
- **Classification** (`begin_boot_on`, first thing in `setup()`, before the banner; the snapshot `PrevBoot` is then immutable and the record is re-armed): reason
  POWERON gives `power`; a crash-class reason (panic, any watchdog, CPU lock-up, brownout) gives `crash` even without a record; no valid record gives
  `no_record`; a valid record with another non-software reason gives `other`; with a software reset: noted cause gives `requested`, handler cause gives
  `unnamed_restart`, nothing noted gives `unexplained` (the reset did not go through `esp_restart()` at all).
- Output: banner lines and the `[OPENHVAC:PREV]` token, see `telemetry_and_diagnostics.md` section 3.5. No `device_boot` key, no HA contract change.
- Limits: a restart that is noted but then fails (for example `esp_ota_mark_app_invalid_rollback` returns an error) leaves the cause in the record until the next
  boot; the named cause is not cleared. The first boot after an OTA from an image without this feature reads `no_record`.

### 3.5 Firmware History & Change Classification (`firmware_history.h`)

OpenHVAC is a universal multi-brand dongle, so after every firmware change Home Assistant needs to know what changed.

**One NVS value.** Namespace `fw_history`, key `last_sha`, a native `u64` (`nvs_set_u64` / `nvs_get_u64`): the first 8 bytes of the
running image's `esp_app_desc_t::app_elf_sha256` (the same SHA as `FirmwareIdentity::sha`, 16 lowercase hex chars; the banner prints
it as "Firmware Build SHA"). It means "which image's change did Home Assistant already receive?": it is written when `device_boot` has been DELIVERED
(`BootReporter::on_device_boot_delivered`), not at boot, so a change is reported at least once and never repeated after delivery. There is no
record, no version byte and no CRC; never add record versioning. Everything else ("from" brand, version, commit, SHA, build time)
comes from the **other OTA slot**, which always holds the previous firmware: after an OTA it is the old image, after a bootloader
rollback it is the image that failed, after `rollback_boot_slot` it is the image the user left. The other slot is read with headers
only (`OtaSlotManager::read_other_slot_identity`, app descriptor + the 80-byte descriptor at 0x120, a few hundred bytes of stack) and
**only when the stored SHA differs from the running SHA or the key does not exist**; a normal reboot reads one NVS key and nothing else.
The key is read first in `OpenHVACCore::setup()` (`BootReporter::load_firmware_history()`, because the lifecycle needs the verdict during its own
setup) and classified in `detect_firmware_change()` (after `wire_subsystems`, before the boot banner; the other slot is the boot's kept
inspection, no flash read). The stamp is written by the first delivery of `device_boot` of a boot, only when it differs from the stored one:
**one NVS write per delivered change, never per connect, and a normal reboot never touches flash.** Later deliveries (reconnects) find the
stamp current. The classification of a boot is fixed for that boot (every `device_boot` of it carries the same `kind` and `boot_id`).

**Classification** (`classify_firmware_change`, pure and table-tested in `tests/cpp/test_firmware_history.cpp`), first match wins:

| # | Rule | Kind | `from` |
| :-: | :--- | :--- | :--- |
| 1 | the lifecycle detected a rollback that `device_boot` has not delivered yet (`SystemLifecycle::is_rollback_unreported()`) | `rollback` | other slot (the image that failed) |
| 2 | stored SHA == running SHA (its change was delivered) | `none` (`none` stays `none`) | none |
| 3 | RTC `revert_pending` (manual `rollback_boot_slot`, not delivered yet) | `revert` | other slot (the image the user left) |
| 4 | other slot holds no OpenHVAC image (fresh device, empty or foreign slot) | `first_install` | none |
| 5 | brand differs (normalized: lower case, `openhvac-` stripped) | `brand_switch` (wins even if the version also differs) | other slot |
| 6 | SemVer greater / lower (full SemVer 2.0 precedence, `v` prefix and build metadata ignored) | `update` / `downgrade` | other slot |
| 7 | same version (or not SemVer), and (different commit **or** different SHA) | `rebuild` | other slot |
| 8 | identical | `none` (no event) | none |

Rule 2 is the dedupe, and rule 1 comes first on purpose: a trial image that fails before its own `device_boot` was delivered never moved
the stamp, so the rolled-back image looks "already handled"; the unreported-rollback flag (RTC `rollback_counted`, or the otadata evidence for a new
image) keeps the classification at `rollback` on every boot until `device_boot` is delivered, then it ends. "No key but the other slot holds a valid image" (a board that ran older firmware) is rules 5 to 8 against that
slot. The SHA is always known for the running image and for any OpenHVAC image in the other slot, so there is no "unknown SHA" case.

`0.1.0-alpha.6 < 0.1.0-alpha.10 < 0.1.0-beta < 0.1.0`. Versions that do not parse as SemVer fall through to the commit check.

**Brand switch cleanup.** The history does not touch the saved recipe. The new brand runs its trial on the compiled base (a recipe
of another brand is never applied: brand tag mismatch). When the image is committed (probation passed), the one call site
`BootReporter::on_image_committed()` (the lifecycle's stability callback) runs `bus_monitor_.erase_recipe_of_other_brand()`: a record
whose brand tag differs from the running brand is erased and `recipe_changed source=brand_switch` is latched; a recipe applied from
Home Assistant during the trial carries the new tag and survives. This is self-healing and independent of the history kind (see
`hvac_bus_monitor_and_recipes.md`).

**Reporting.** The change is announced by the `kind` (and `from_*`) of the `device_boot` event, sent on every connect through the checked
delivery path and held back until a client that subscribed to actions received it (see 3.8.1 for what is lost across a reboot). It is stored in
`PlatformSnapshot::history.last_change` for the `history` telemetry subpath, and printed in the boot banner as `Firmware Change` and
`Other Slot` lines after `Active Boot Slot`, and as the `[OPENHVAC:CHANGE]` token at every boot.

**At-least-once, by sequence (host-tested in `test_wp_id1b.cpp`).**

| Sequence | Boot N | Boot N+1 |
| :--- | :--- | :--- |
| update, HA never reached before a reset | `update` (stamp unchanged) | `update` again (same `from_*`, new `boot_id`); after delivery one NVS write, then `none` |
| brand switch, reset before delivery | `brand_switch` | `brand_switch` again |
| rollback of a trial that delivered its own `device_boot`, reset before delivery | `rollback` | `rollback`, `rollback_count` unchanged; after delivery `none` |
| bootloader rollback of a trial that never delivered (RTC survived) | `rollback`, reason `reset_during_trial`, counted once | `rollback` again; delivery needs no NVS write (the stamp already equals the running image) |
| revert, reset before delivery (RTC survived) | `revert` | `revert` again; cleared at delivery |
| a boot whose change was delivered | `none` | `none`, no flash write |

### 3.6 Wi-Fi Gate of the Probation (`wifi_gate.h`)

A device that cannot reach the network can never be updated again, but "no Wi-Fi at the ceiling" is not always the
firmware's fault: the router may be off or the user may have changed the password. At the 300 s ceiling
(`EXTENDED_PROBATION_MAX_MS`) the pure function `evaluate_wifi_gate(WifiGateEvidence)` decides from what the radio saw.
A connection still commits as early as the other gates allow (30 s); the table below only matters when it is not connected.

| What the radio saw | Verdict (`wifi_gate`) | Probation outcome |
| :--- | :--- | :--- |
| connected | `connected` | commit (the other gates must pass), seal reason `probation_passed` |
| own SSID in the scan, last disconnect reason is a wrong-password class (`AUTH_FAIL` 202, `4WAY_HANDSHAKE_TIMEOUT` 15, `HANDSHAKE_TIMEOUT` 204) | `credentials_changed` | commit: the credentials are the same NVS credentials the old firmware used, so this is not the new firmware's fault |
| own SSID in the scan, no connection, any other reason | `wifi_cannot_associate` | condemn: rollback, reason `wifi_cannot_associate` |
| own SSID not in the scan, other APs visible | `router_absent` | commit: the radio works, the router is down |
| no STA credentials (never provisioned), the setup hotspot (`wifi: ap:`) is up, OTA transport gate passes | `setup_ap_ok` | commit as early as the other gates allow (30 s): the image was uploaded through the hotspot, so the radio is proven. Seal reason `setup_ap_ok` |
| no APs at all, driver not up, own SSID unknown, or no credentials and the hotspot is not up | `no_evidence` | stay on trial: no commit, no condemn; commits as soon as Wi-Fi works; a reset rolls back (strict rollback) |

```mermaid
flowchart TD
    A[poll_runtime, trial, uptime >= 30 s] --> B{other gates pass?}
    B -- no, critical --> R[condemn: rollback]
    B -- yes --> C{Wi-Fi connected?}
    C -- yes --> K[commit: probation_passed]
    C -- no --> AP{no STA credentials, hotspot up, OTA gate ok?}
    AP -- yes --> K4[commit: setup_ap_ok]
    AP -- no --> D{uptime >= 300 s?}
    D -- no --> W[wait, re-evaluate in 5 s]
    D -- yes --> E{own SSID in the latest scan?}
    E -- no, other APs seen --> K2[commit: router_absent]
    E -- no APs / unknown --> W
    E -- yes --> F{last disconnect = wrong password class?}
    F -- yes --> K3[commit: credentials_changed]
    F -- no --> R2[condemn: wifi_cannot_associate]
```

**Where the evidence comes from (checked in the 2026.10.2 sources).** The gate never starts a scan: ESPHome's
`WIFI_EVENT_SCAN_DONE` handler (`wifi_component_esp_idf.cpp`) unconditionally consumes the driver's AP list and resets its own
scan state, and a scan while it is connecting fails, so a foreign `esp_wifi_scan_start()` would corrupt its retry state
machine. Since 2026-12-21 the image does not set `fast_connect` (see "Access point choice and roaming" below), so ESPHome scans
at every connect (and once after the captive portal starts), and the gate reads those results through the public `WiFiScanResultsListener` (`WifiGateObserver`, registered at setup; the
Python side requests the listener slot and full, unfiltered results with `wifi.request_wifi_scan_results()` and
`request_wifi_scan_results_listener()`). Disconnect reasons come from a second read-only handler on the IDF event
`WIFI_EVENT_STA_DISCONNECTED` (it stores one byte; ESPHome's own handler is unaffected). The own SSID is
`WiFiComponent::get_sta().get_ssid()`. "No credentials" is an empty STA SSID (`get_sta()` returns an empty `WiFiAP` when no station
is configured or saved); "hotspot up" is `WiFiComponent::is_ap_active()` (`wifi_component.h`, true between `WIFI_EVENT_AP_START`
and `WIFI_EVENT_AP_STOP`). Both are read live at every evaluation. The OTA transport flag in the evidence is gate 1 (set by the
qualifier, not the observer).

**Console cadence.** Evaluation stays every 5 s, but the scorecard is printed only when the failure reason or the Wi-Fi gate
verdict differs from the last printed one, and at the final commit or condemn (`ScorecardThrottle`). Between, one line
`[OTA] Probation waiting: <reason>, <n> s` at most every 60 s (`PROBATION_STATUS_INTERVAL_MS`).

**Telemetry (`ota` subpath).** `trial_active`, `seal_reason`, and while (and after) the boot was a trial `wifi_gate`, `wifi_aps`,
`wifi_own_ssid`, `wifi_last_reason`. The verdict and evidence are also on the console scorecard (Gate 5) and in the
`flash_stability_sealed` event (`reason`, `wifi_gate`).

**Access point choice and roaming (decided 2026-12-21).** Symptom from the field: a unit with two access points on one SSID sat
at -90 dBm on the far one and returned to -50 dBm only after the router was restarted. Cause: `fast_connect: true` (set since
2026-11-08, no recorded reason) skips the scan, tries the last saved BSSID and channel first (`storage: flash` is the ESP32
default, so it survives power loss) and otherwise takes the first AP that answers. The image no longer sets it, so every connect
scans and tries the strongest AP of the SSID first. Cost: the connect takes a few seconds longer, also after an OTA reboot
(not measured yet).

ESPHome's `post_connect_roaming` stays at its default (`true`; confirmed in the generated 2026.10.2 config). After a connect to a
non-hidden network it looks for a same-SSID AP that is at least 10 dB stronger, checks up to 3 times at 5 minute intervals and
then stops; a disconnect that was not a roam resets the counter. The API connection drops briefly while it switches. Two limits
follow: it does not catch a signal that degrades after the first 15 minutes, and it does nothing on a hidden SSID. If units
still stay on a far AP later, the planned step is an `interval:` that calls the `wifi.roam` action (`force_roam_check()`, present
in 2026.10.2) once an hour while the RSSI is below about -80 dBm; it keeps the 10 dB rule, so it cannot flap, and it uses
ESPHome's own scan path, which the gate paragraph above says must not be bypassed. `enable_btm` / `enable_rrm` are off: they need
router support and switch the basic roaming off.

Open points, not verified on a board: (1) whether a roaming scan reaches `WifiGateObserver` or disturbs the 300 s Wi-Fi gate
(`WiFiComponent::request_roaming_suppression()` exists behind `USE_WIFI_RUNTIME_ROAMING_SUPPRESSION` if it has to be paused during
a trial); (2) the connect time without `fast_connect`; (3) the factory test tooling treats the log line `Starting fast_connect` as an end
marker of its boot capture, which no longer appears, so the capture now ends at
`setup() finished` or `WIFI_ONLINE`.

### 3.7 OTA Started During the Trial, and Slot-Swap Refusal

**OTA during the trial.** An update overwrites the other slot (the rollback target) and rewrites otadata, so a trial image must
be sealed *before* it starts. `OtaSlotManager::install_ota_guard` registers the owner's `on_started` sink; on `OTA_STARTED`
`OpenHVACCore` calls `SystemLifecycle::seal_trial_for_ota()`, which runs the normal commit path (`commit_stable_slot()`,
`StabilityQualifiedEvent` with `reason: "ota_started"`, status LED, `on_image_committed()` recipe hook).

```mermaid
sequenceDiagram
    autonumber
    participant HA as Home Assistant
    participant OTA as ESPHome OTA (port 3232)
    participant G as OTA state listener
    participant LC as SystemLifecycle
    participant IDF as ESP-IDF otadata
    Note over LC: running image is PENDING_VERIFY (trial)
    HA->>OTA: start update
    OTA->>G: notify_state_(OTA_STARTED) (before backend begin)
    G->>LC: seal_trial_for_ota()
    LC->>IDF: esp_ota_mark_app_valid_cancel_rollback() (running entry VALID)
    LC-->>HA: flash_stability_sealed {reason: ota_started}
    OTA->>IDF: begin(): erase inactive otadata sector, write image
    OTA->>IDF: end(): esp_ota_set_boot_partition(new) (new entry NEW)
    OTA->>G: notify_state_(OTA_COMPLETED) (brand guard)
    Note over IDF: [old VALID, new NEW]: a failed new image rolls back to the sealed old one
```

What was verified in the sources: `esp_ota_resume()` (the native backend, `USE_OTA_BLOCK_ERASE_AHEAD`) calls
`esp_ota_invalidate_inactive_ota_data_slot()`, which erases the *inactive* otadata sector, and `esp_ota_set_boot_partition()` /
`esp_rewrite_ota_data()` writes the new entry into that same sector. During a trial the inactive sector holds the previous
VALID entry; after the update the trial image is left `PENDING_VERIFY` beside a `NEW` entry, and a reset aborts both, leaving
the bootloader no valid entry ("no valid otadata: try the default / all partitions"). Sealing first makes the running entry
`VALID`, so the layout after the update is `[old VALID, new NEW]`. Native OTA notifies `OTA_STARTED` synchronously **before**
`backend_->begin()` (`ota_esphome.cpp`). `web_server` OTA notifies deferred (main loop) while its upload task already calls
`begin()`; there ESPHome's own backend marks the app valid inside `begin()` (our `USE_OTA_ROLLBACK` define makes
`ota_backend_esp_idf.cpp` do this) before it touches otadata, and the deferred listener then brings OpenHVAC's state, event and
recipe hook in line. `commit_stable_slot()` refuses once `esp_ota_get_boot_partition()` no longer equals the running partition:
`esp_ota_mark_app_valid_cancel_rollback()` marks the *active* otadata entry, which after an OTA is the new, unverified image.

Stack budget (inside the OTA handler on the loop task, ~4.5 KB headroom): no local in the listener; the sink builds one
`StabilityQualifiedEvent` (~50 B), the commit holds two 32-byte otadata entries, the recipe hook one NVS read of a recipe
record (< 100 B). No `esp_image_verify`, no large buffer.

**Slot swap during the trial.** `esp_ota_set_boot_partition()` writes the new entry into the OTHER otadata sector, which holds
the previous VALID entry. `OpenHVACCore::request_slot_swap()` (the `rollback_boot_slot` service) therefore asks
`swap_refusal_reason()` first: `trial_active` while `is_running_image_on_trial()` (RTC latch, or otadata `PENDING_VERIFY`/`NEW`),
`inactive_slot_invalid` when the pre-flight inspection fails. The pre-flight is headers only, so a half-written slot (an
interrupted OTA) still passes it; the full image check then fails inside `esp_ota_set_boot_partition()` (`Checksum failed`,
`ESP_ERR_OTA_VALIDATE_FAILED`, seen on the bench: a 323 ms loop stall, device stays on the running slot). That late
failure cancels the trial latch, marks the kept inspection unverifiable (`mark_other_slot_unverifiable()`: the slot now reads
`invalid` and is no longer offered) and dispatches `slot_swap_refused {reason: image_verify_failed}`, which arrives AFTER
`ota_slot_swap_initiated`; a client that waits for the reboot must treat it as the end of the attempt. A refusal prints a console error (`fputs`), dispatches the
immediate `slot_swap_refused {reason}` event, changes nothing and returns false. `execute_safe_slot_swap()` repeats the trial
check itself.

```mermaid
sequenceDiagram
    participant HA as Home Assistant
    participant C as OpenHVACCore
    participant O as OtaSlotManager
    HA->>C: rollback_boot_slot
    C->>O: swap_refusal_reason()
    alt running image on trial
        O-->>C: "trial_active"
        C-->>HA: slot_swap_refused {reason: trial_active}
    else other slot unsafe
        O-->>C: "inactive_slot_invalid"
        C-->>HA: slot_swap_refused {reason: inactive_slot_invalid}
    else allowed
        C-->>HA: ota_slot_swap_initiated
        C->>O: execute_safe_slot_swap() (arm latch, set boot partition, reboot)
    end
```

### 3.8 Rollback Reasons and Event Delivery

Reasons carried by `ota_rollback` (`reason`) and `fail_reason`:

| Reason | Meaning |
| :--- | :--- |
| `reset_during_trial` | No RTC alert: the trial image was reset (power cut, crash, manual reset) and the bootloader rolled it back |
| `wifi_cannot_associate` | At the 300 s ceiling the own SSID was visible but the station never connected (not a wrong-password reason) |
| `ota_component_failed`, `scheduler_starvation`, `dram_starvation`, `dram_fragmentation`, `stack_headroom_low` | The trial image failed that gate and condemned itself |
| `panic_crash`, `interrupt_watchdog`, `task_watchdog`, `other_watchdog`, `supply_brownout`, `bootloop_detected` | Silicon reset codes (< 0x100) kept for compatibility |

The failure code in RTC RAM is either an `esp_reset_reason_t` (< `0x100`) or `0x100 + QualificationFailureReason`
(`fail_code_for_qualification`); before, a qualification failure was stored as its bare enum value and could be read back as a
silicon reset reason (a scheduler starvation showed as `interrupt_watchdog`).

**Delivery.** `detect_rollback()` does not clear the RTC `pending_alert`. The `ota_rollback` event is latched in the
`EventDispatcher`; the latch is flushed only when a client that subscribed to HA actions actually received the event
(`emit_event()` returns true, see `events_and_status_led.md` 3.1), and only then does the ack callback call
`RtcStateStore::acknowledge_alert()`. An API client that is connected but not yet subscribed does not swallow the event: it stays
latched and is retried every 500 ms. A reboot (soft reset) before delivery finds the alert again and re-latches the event; only
a power loss (RTC RAM is `RTC_NOINIT`) drops it.

### 3.8.1 Edge Cases and Known Limits of Rollback Reporting

| Situation | What Home Assistant sees | Why |
| :--- | :--- | :--- |
| Power cut during the trial, after the trial image delivered `device_boot` (board test B6) | `ota_rollback` with `reason: reset_during_trial` plus `device_boot kind=rollback`, each once; `rollback_count` restarts at 1 (RTC lost) | Otadata says "running VALID, other ABORTED" and the history says the running image is new (the NVS stamp names the trial image), so `decide_rollback_signal()` accepts and counts it without RTC flags |
| Crash or reset during the trial BEFORE it delivered `device_boot` (RTC survived: panic, watchdog, reset) | `device_boot kind=rollback` (reason `reset_during_trial`), and `ota_rollback` | The RTC `trial_seen` flag is the evidence: the stamp still equals the old image |
| Power cut during a trial that never delivered `device_boot` | **nothing**: `device_boot kind=none` | RTC lost, otadata evidence needs the stamp to differ from the running image, and it does not. Documented limit; the trial image is `condemned` in `prev_status` and HA sees the failed OTA only as the unchanged version |
| A **second** power cut before the rollback was delivered | `ota_rollback` is lost, `device_boot kind=rollback` still arrives (the stamp is unchanged until delivery) | RTC alert gone, otadata evidence stays while the stamp differs |
| Reboot or power cut before HA subscribed (any change) | `device_boot` with the same `kind` again at the next boot; `trial_started` lost | The stamp is written only after delivery; latches are RAM only |
| Two reboots in a row after one OTA, after delivery | exactly one `kind=update`, then `none` | Second boot: stored stamp == running image, rule 2 |
| Rollback state persists across later boots | not re-reported | the RTC flags are cleared at delivery and the otadata state counts only for a new image per the history |
| `rollback_boot_slot` (revert), reset before delivery | `kind=revert` again | RTC `revert_pending`, kept until delivery; a power cut before delivery turns it into the plain image comparison |
| HA client connected but not subscribed | nothing yet, then `device_boot` and all latched events together once it subscribes | delivery contract in `events_and_status_led.md` 3.1 |

`ota_rollback` is therefore the reliable signal after a soft reset or a self-condemned trial, and `device_boot` is the
reliable signal for "what image is running now and what changed". Neither is a guaranteed-delivery channel across a power loss; HA should treat
the `ota` / `history` telemetry slices as the source of truth and the events as hints to refresh them.

### 3.8.2 Console markers for the OTA lifecycle

Every step above is also written as a one-line `[OPENHVAC:*]` token on the UART0 console (and to a connected TCP diagnostic
client): `CHANGE` (every boot; the `kind` / `from_*` of the `device_boot` event of that boot), `DEVICE_BOOT` (the event was delivered; `stamped=1` on the delivery that wrote the history stamp), `TRIAL`, `COMMIT`, `ROLLBACK`, `SWAP` (`initiated`, `refused`, `failed`), `OTA` (`started`,
`rejected`, `failed`), `RECOVERY` and `SLOTS` (the running slot and what the other slot holds: one settled line at the end of `setup()`, again only when it changes, for example `invalid` after a failed swap verify). They carry the same facts as the Home Assistant events plus `up_ms`, so tools can follow an OTA from
the console alone, even with Wi-Fi or HA down, and can compare the console with the events HA received. Format, key order and
rules: `telemetry_and_diagnostics.md` section 3.5; formatter and tests: `lifecycle_tokens.h`, `test_lifecycle_tokens.cpp`.

### 3.9 Verdicts (`SystemEvaluator`)

Pure functions, evaluated on demand for telemetry:

| Verdict | Values | Rule |
| :--- | :--- | :--- |
| `flash_status` / `fail_reason` | `rolled_back`, `verifying`, `degraded`, `verified` | Rolled back first; then trial not yet stable; then profile mismatch, power fault, brownout reset (each `degraded` with its reason); otherwise `verified` |
| `bus_status` | `bus_state_to_key(BusState)` | See [`hvac_bus_monitor_and_recipes.md`](hvac_bus_monitor_and_recipes.md) |
| `power_status` | `brownout_risk`, `rf_sag_warning`, `nominal` | Fault, then dip over 250 mV |
| `identity_status` | `unknown_revision`, `signed`, `unsigned` | Unknown revision first, then whether signature bytes are present (not verified on device) |

---

## 4. Hardware & Memory Constraints

| Constraint | Budget / Value | Rationale |
| :--- | :--- | :--- |
| **Execution context** | Main loop, cooperative | Qualification metrics are gathered at most every 5 s after the first 30 s |
| **Blocking** | `delay(200)` in the guarded swap; `esp_image_verify` inside `esp_ota_set_boot_partition()` on a swap only | Inspection is headers only (no hashing). `OtaSlotManager` keeps the result for the boot, so nothing polls flash |
| **RTC RAM** | 92-byte `SystemRtcStore` (owned by `RtcStateStore`) | `RTC_NOINIT`: survives soft resets, not power loss |
| **Flash writes** | `otadata` only, by ESP-IDF, on swap, commit and rollback | No runtime counters are written to flash |
| **Stack** | Inspection: 80-byte descriptor + 256-byte app descriptor, no scan buffer | Runs on the calling task (main loop, about 8 KB stack) and inside the OTA callback |
| **Heap** | `std::string` members for failed slot, version and reason, and in `SlotInspectionResult` | Set during rollback handling and inspection |
| **Console** | `fputs` / `snprintf` into bounded buffers | Scorecards use `BootQualifier::log_scorecard` |
| **Interrupt context** | Unsafe | |

Required build flags (`yaml/board/esp32_4mb.yaml`, `__init__.py`): `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`,
`CONFIG_APP_ROLLBACK_ENABLE`, and `USE_OTA_ROLLBACK` so ESPHome leaves new images unvalidated for OpenHVAC to commit.
ESPHome's own safe mode is replaced by this supervisor.

---

## 5. Public API Specification & Usage

```cpp
// Boot (OpenHVACCore::bootstrap_hardware)
void SystemLifecycle::setup(bool image_is_new = true);         // boot clock, init(), reset reason
void SystemLifecycle::set_radio_mode(RadioMode mode);          // result of ProvisioningGuard::evaluate_boot_window()

// Cooperative tick
void SystemLifecycle::loop(uint32_t now, bool is_hardware_safe = true, bool is_wifi_connected = true, uint32_t max_loop_ms = 0);

// State
LifecycleState SystemLifecycle::get_state() const;
bool SystemLifecycle::is_ota_trial() const;
bool SystemLifecycle::is_safe_recovery() const;
uint16_t SystemLifecycle::get_trial_remaining_s(uint32_t now_ms = 0) const;
static uint32_t SystemLifecycle::get_boot_count();             // returns 1 when the RTC magic is invalid
static uint32_t SystemLifecycle::get_unstable_reboot_count();

// Slot management
bool OtaSlotManager::is_swap_ready() const;
bool OtaSlotManager::execute_safe_slot_swap();
const char *OtaSlotManager::swap_refusal_reason() const;       // nullptr = allowed
static bool OtaSlotManager::is_running_image_on_trial();
static RollbackDetectionResult OtaSlotManager::detect_rollback(bool image_is_new);  // read-only
bool SystemLifecycle::seal_trial_for_ota(uint32_t uptime_ms);   // OTA_STARTED: seal first (reason ota_started)
bool OpenHVACCore::request_slot_swap();                          // refusal event, initiated event, swap

// Pure, host-testable decisions
WifiGateVerdict evaluate_wifi_gate(const WifiGateEvidence &e);
const char *rollback_reason_for_boot(bool rtc_alert_pending, uint32_t fail_code);
const char *slot_swap_refusal_reason(bool running_image_on_trial, bool inactive_slot_safe);
bool is_ota_transport_ready(bool registered, bool failed, bool setup_complete);
QualificationFailureReason evaluate_boot_qualification(const BootQualificationMetrics &m);
LifecycleState evaluate_lifecycle_state(LifecycleState cur, const OtaBootState &ota, bool hw_safe);
```

```yaml
# yaml/services/common.yaml
api:
  services:
    - service: rollback_boot_slot
      then:
        # Refused (slot_swap_refused event) while the running image is on OTA probation or the other slot is unsafe.
        - lambda: 'id(core_system)->request_slot_swap();'
```

Fault injection for bench validation (`fault_injection:` YAML key, compiled out unless `OPENHVAC_FAULT_INJECTION`):
`BOOT_PANIC`, `TWDT_FREEZE`, `DRAM_STARVATION`, `SCHEDULER_PEG`, `WIFI_BLACKOUT`, `SAFE_RECOVERY_LOOP`. The matrix is
defined per profile (trigger time, console, tokens, events, end state) in [`ota_bench_cases.md`](ota_bench_cases.md) R1 to R6.
Notes on the injector: `BOOT_PANIC` aborts at the end of `setup()` (after the history stamp and the boot tokens, so the rollback is
reportable); `WIFI_BLACKOUT` also reports a scan that lists the own SSID, so the 300 s ceiling condemns the image instead of
waiting on `no_evidence`; `SAFE_RECOVERY_LOOP` crashes 5 s into every boot after the first crash (the first run crashes after its
commit), because the unstable counter is cleared after 5 minutes of stable runtime; the injector is disarmed in Safe Recovery.

---

## 6. Known Decoupling Opportunities & Future Improvements

- **Safe Recovery threshold.** `UNSTABLE_BOOT_THRESHOLD` (3) applies to a committed image only; a trial image rolls back on its
  first reset.
- **Counters are per power session.** `rollback_count` (every rollback, counted once, see 3.4) and `boot_count` reset on power loss because they live in
  `RTC_NOINIT`. If lifetime totals matter for fleet analytics, persist a rate-limited copy to NVS on rollback only.
- **State is shared across two classes (closed).** The RTC record has one owner, `RtcStateStore`; no other file reads or writes it
  (the 109 raw accesses and 29 hand-written `magic` checks are gone). Open: `record_fail_reset_code` and `arm_trial` claim an invalid
  store only partially (the other counters keep whatever bytes were there). Pinned by `test_rtc_state_store` as historical behaviour,
  not changed by the refactor; worth a separate look.
- **A never-provisioned device on trial.** With no Wi-Fi credentials and the setup hotspot up the gate
  returns `setup_ap_ok` and the image commits. If the hotspot is not up (it is stopped by ESPHome after a timeout) the verdict
  stays `no_evidence` and the trial waits; a reset rolls it back.
- **Identity verdict does not verify the signature.** `signed` means "signature bytes present"; factory tooling verifies.
  See [`hardware_identity_and_provisioning.md`](hardware_identity_and_provisioning.md).
- **Naming.** The scorecard shows five gates (OTA transport, loop scheduler, DRAM, stack, Wi-Fi link); `evaluate_boot_qualification` has seven ordered checks (§3.1).
- **Missing descriptor.** An image without an OpenHVAC descriptor is rejected, and the normal OTA paths
  are guarded by the OTA-completed listener (§3.3). Images from before the descriptor existed must be flashed by cable: factory tooling,
  or wires soldered to the test pads.
- **Inspection cost on the main loop: fixed.** The inspection is headers only, once per boot. The full
  verification runs only inside `esp_ota_set_boot_partition()` on a swap.
