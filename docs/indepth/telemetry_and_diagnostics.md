# Module Specification: Telemetry & Diagnostics

> **In-depth guide to the observability pipeline**: `TelemetryStreamer`, `DiagServer`, `DiagOrchestrator`,
> `FlightLogBuffer`, `DiagnosticTagFilter`, `BootBanner` and `TelemetryDispatcher`.
> Follows [`MODULE_TEMPLATE.md`](MODULE_TEMPLATE.md). The physical bus that feeds it is documented in
> [`hvac_bus_monitor_and_recipes.md`](hvac_bus_monitor_and_recipes.md).

---

## 1. Domain Identity & Bounded Context

| Attribute | Specification |
| :--- | :--- |
| **Module Names** | `TelemetryStreamer`, `DiagServer`, `DiagOrchestrator`, `FlightLogBuffer`, `DiagnosticTagFilter`, `BootBanner`, `TelemetryDispatcher` |
| **Source Directory** | `components/openhvac_core/modules/telemetry/` |
| **Domain Scope** | Observability (human-facing diagnostics and machine-facing telemetry) |
| **Mediator Accessors** | `core.telemetry()` (`TelemetryStreamer`), `core.diag()` (`DiagServer`) |
| **Primary Consumers** | `OpenHVACCore` (wiring, loop), `BusMonitor` (frame callback), YAML services (`set_verbose_debug`), Home Assistant (`api.respond` slices), engineers connected to TCP 8888 |

### 1.1 Architectural Purpose

The pipeline answers two different questions through two deliberately separate channels:

| Channel | Audience | Transport | Shape |
| :--- | :--- | :--- | :--- |
| **Diagnostic stream** | A human with `nc`/`telnet` | TCP port `8888` (`ports::DIAG_SERVER`): plain without an API key, Noise with one ([`diag_encryption_spec.md`](diag_encryption_spec.md)) | Free text: banner, boot log replay, live frames, logs, health boxes |
| **Telemetry slices** | Home Assistant | ESPHome Native API (`api.respond`) | Bounded JSON, six fixed subpaths |

The diagnostic stream never shares sockets, buffers or locks with the Native API, so a stuck or slow
diagnostic client cannot affect Home Assistant.

### 1.2 Boundary Guardrails

- **Strictly owns**
  - The diagnostic TCP socket, its session and its 10 s inactivity watchdog (`DiagServer`).
  - The *ordering contract* of a diagnostic session: banner → boot log → held frames → live (`DiagOrchestrator`).
  - The 8 KB frozen boot capture (`FlightLogBuffer`). Bus frames are stored whole, up to 256 bytes, in the compact form of `frame_hex.h` (appended in small chunks; before 2026-11-30 a 256-byte line buffer cut an 82-byte Hisense frame to about 77 bytes).
  - Log-tag admission rules (`DiagnosticTagFilter`).
  - JSON slice shapes (`TelemetryDispatcher`).
- **Strictly delegated / out of bounds**
  - Producing frames and bus verdicts: `BusMonitor`, `SystemEvaluator`.
  - Console banner *content* assembly lives in `BootBanner`, which only formats; it never decides *when* to emit.
  - Wi-Fi/API transport: ESPHome.
  - Any persistent storage. Nothing in this domain writes NVS.

---

## 2. Architecture & State Model

### 2.1 Component Architecture

```mermaid
classDiagram
    class TelemetryStreamer {
        -DiagnosticTagFilter tag_filter_
        -FlightLogBuffer flight_log_
        -DiagOrchestrator orchestrator_
        +on_bus_frame(ts, dir, data, len)
        +intercept_log_message(level, tag, msg, len)
        +on_diag_connect(core)
        +live_diag() DiagServer*
        +loop(now, core)
    }
    class DiagOrchestrator {
        -OrchestratorPhase phase_
        -HeldFrame hold_queue_[16]
        +on_client_connected(banner)
        +live_stream() DiagServer*
        +post_bus_frame(...)
        +loop()
    }
    class DiagServer {
        +send(data, len)
        +send_chunk_nonblocking(data, len) int
        +set_reliable_send(bool)
        +kick_watchdog(ms)
    }
    class FlightLogBuffer {
        +record(ts, tag, msg, len)
        +record_frame(ts, dir, data, len)
        +get_boot_buffer() char*
    }
    class DiagnosticTagFilter {
        +matches(tag) bool
    }
    class BootBanner {
        +dump(core, stream)
        +dump_health_telemetry(health, stream, emit_log)
    }
    TelemetryStreamer *-- DiagnosticTagFilter
    TelemetryStreamer *-- FlightLogBuffer
    TelemetryStreamer *-- DiagOrchestrator
    TelemetryStreamer ..> BootBanner : formats output
    DiagOrchestrator --> DiagServer : sole writer of session text
    DiagOrchestrator --> FlightLogBuffer : replays boot zone
```

`TelemetryDispatcher` is stateless and sits outside this graph: it reads `OpenHVACCore` and writes JSON into
an `api.respond` response (see §3.3).

### 2.2 Diagnostic Session State Machine (`OrchestratorPhase`)

A phase is "held" when the **replay semaphore** is taken. While it is held, no live producer may write to the client.

```mermaid
stateDiagram-v2
    [*] --> IDLE
    IDLE --> REPLAY_BOOT_LOG : client connects, boot zone not empty
    IDLE --> DRAIN_HOLD_BUFFER : client connects, boot zone empty
    REPLAY_BOOT_LOG --> DRAIN_HOLD_BUFFER : cursor reached end of boot log
    DRAIN_HOLD_BUFFER --> LIVE_STREAMING : hold queue empty
    REPLAY_BOOT_LOG --> IDLE : client gone / fatal send error
    DRAIN_HOLD_BUFFER --> IDLE : client gone
    LIVE_STREAMING --> IDLE : client gone
```

| Phase | Semaphore | Behavior per `loop()` tick | Exit |
| :--- | :---: | :--- | :--- |
| `IDLE` | free | Nothing | Client connects |
| `REPLAY_BOOT_LOG` | **held** | Offer up to `CHUNK_SIZE` (512 B) of the boot zone to the socket; advance cursor by what was accepted; kick watchdog on progress; `0` accepted means the TCP window is full, so yield | Cursor at end → send divider |
| `DRAIN_HOLD_BUFFER` | **held** | First tick: "LIVE BUS SNIFFER ACTIVE" notice. Then flush up to `DRAIN_FRAMES_PER_TICK` (2) held frames | Queue empty → emit gate summary |
| `LIVE_STREAMING` | free | Nothing (producers write directly) | Client gone |

Invariants:

1. The semaphore is taken **before the first banner byte** is emitted, so nothing can interleave with the banner.
2. A client that disappears is detected in `loop()` (`is_client_connected()` false) and resets all session state.
3. A reconnect always replays from byte 0 with empty counters.

### 2.3 What a gated producer experiences

| Producer | While held | Why |
| :--- | :--- | :--- |
| Bus frame (`post_bus_frame`) | Copied into the 16-slot hold queue (oldest evicted when full, counted) | Frames are the one stream where order and content matter to an engineer |
| Log line, climate state, health box, HVAC-online banner | `live_diag()` returns `nullptr`; the write is **counted, not queued** | These are periodic or state-snapshot data; the next emission carries the current truth |

When the stream goes live, a single line reports any loss:
`[replay gate: N frame(s) evicted, M log/status line(s) suppressed]`. Silence means nothing was lost.

> **UART and flight-log output are never gated.** Only the TCP copy is suppressed (`live_diag()` passed as
> `nullptr` to `BootBanner::dump_health_telemetry` still logs to the console).

---

## 3. Component Interaction & Mechanics

### 3.1 Connect and Replay Sequence

```mermaid
sequenceDiagram
    autonumber
    participant DS as DiagServer
    participant Core as OpenHVACCore
    participant TS as TelemetryStreamer
    participant O as DiagOrchestrator
    participant FL as FlightLogBuffer
    participant BM as BusMonitor

    DS->>Core: on_connect callback (new TCP client)
    Core->>TS: on_diag_connect(core)
    TS->>O: on_client_connected(banner lambda)
    Note over O: phase = REPLAY_BOOT_LOG (or DRAIN if boot zone empty)<br/>semaphore taken
    O->>DS: set_reliable_send(true)
    O->>DS: banner via BootBanner::dump
    O->>DS: boot-log header
    O->>DS: set_reliable_send(false)
    BM-->>TS: on_bus_frame (during replay)
    TS->>O: post_bus_frame
    O->>O: push_held_frame (queue)
    loop every Core loop tick
        Core->>TS: loop(now, core)
        TS->>O: loop()
        O->>FL: get_boot_buffer()
        O->>DS: send_chunk_nonblocking(512 B)
        DS-->>O: bytes accepted (0 = window full, <0 = fatal)
    end
    O->>DS: divider, then "LIVE BUS SNIFFER ACTIVE"
    O->>DS: 2 held frames per tick until empty
    O->>DS: gate summary (only if something was dropped)
    Note over O: phase = LIVE_STREAMING
```

### 3.2 Key Mechanics

**Reliable vs. best-effort sends.** `DiagServer::send()` is non-blocking: if the TCP window is full, the remainder
is dropped and counted in `dropped_bytes_`. The connect-time banner is multi-KB and must arrive intact, so the
orchestrator wraps it (and the boot-log headers) in `set_reliable_send(true)`, which allows up to 5 bounded
`vTaskDelay(1)` yields. Live producers never enable it. The boot log itself is not sent that way: it is paced
through `send_chunk_nonblocking`, so a slow client costs no blocking at all.

**Watchdog.** The client has 10 s (`timeouts::DIAG_SERVER_WATCHDOG_MS`) without keystrokes before the socket is
closed. Replay progress and every live frame refresh the deadline, so a streaming session stays open and an
idle one is reaped.

**Frame formatting.** `[+SS.mmms] RX <- [NNB] AA BB ...`. Timestamps are built from integer seconds and
milliseconds, so they stay exact at any uptime (a `float` loses millisecond resolution after roughly 4.5 h).
Payloads are clamped to `MAX_FRAME_PAYLOAD` (256 B) on both the held and live paths, so the line buffer
(`FRAME_LINE_MAX` = 811 B) can never overflow.

**Boot capture.** `FlightLogBuffer` holds one zone: 8 KB (`flight_log::BOOT_LOG_BUFFER_SIZE`) of log records and
frames recorded until the first of two limits: the memory limit (the 8 KB, with the `[BOOT LOG SEALED: CAPACITY REACHED]` banner) or the
time limit `BOOT_FREEZE_TIME_MS` (120 s after boot: the cold boot, the handshake, the first polls and the 30 s OTA seal fit with room to
spare, and a quiet unit does not keep a "boot" capture open for hours). After that it is
frozen and read-only. It is appended to from the main loop only.

**Compact frames (boot capture only).** The spaced format (3 characters per byte) sealed the 8 KB capture after about 25 s on a unit that
polls every 2 s (a 21-byte TX poll plus a 160-byte status frame that is 126 zero bytes). The capture now stores each frame body as
two uppercase hex digits per byte with no separator, and a run of 4 or more equal bytes as `XXxN` (`00x83`), a run token being separated from
its neighbours by one space (`F4F50140970100FE 01x4 006600010100201A121180800001A1 00x11 05 00x5 ...`). A frame whose bytes AND real length equal
the previous frame in the same direction is stored as `=prev xN` (N = consecutive occurrences, saturating at 9999), so the lines stay
chronological. One poll cycle drops from 595 to about 73 characters: the 8 KB lasts about 2 minutes at a 2 s poll, so the 120 s time limit normally freezes the capture before the memory does
(a chattier unit seals on memory earlier, which is the intended fallback).
The live console log (`log_uart_frame`) and the TCP stream keep the plain spaced format; the lines still contain the `TX ->` / `RX <-`
markers (`toolchain/sniffer.py` and the HA terminal filter match only those). Cost: `FrameMemo` x2 = about 530 B of RAM in the
`FlightLogBuffer` member; the formatter (`frame_hex::format_compact`) is pure, allocation-free and uses no snprintf. With `OPENHVAC_ENABLE_FLIGHT_LOG=0` the buffer
compiles to no-ops and a session goes straight to `DRAIN_HOLD_BUFFER`.

**Tag filter (`DiagnosticTagFilter`).** Controls which third-party (HVAC library) log lines are admitted.
- Rules come from the comma-separated `diagnostic_tags` YAML key; quotes, brackets and whitespace are stripped,
  matching is case-insensitive and de-duplicated.
- `CN105` matches `CN105`, `CN105_CONN`, `CN105.packet` (delimiters `_ . - : /`) but not `CN105X`.
- `CN105*` is an explicit prefix wildcard; `*` alone admits everything except a list of noisy ESPHome
  background prefixes (`wifi`, `api`, `mdns`, `ota`, ...).
- **Anti-recursion:** tags beginning with `openhvac` are rejected, except the allow-listed
  `openhvac.health|banner|bus|events|power|diag_server`. This stops the diagnostic path from logging about
  itself. `TelemetryStreamer` adds an `in_log_callback_` re-entrancy guard on top.

### 3.3 Home Assistant Telemetry Slices (`TelemetryDispatcher`)

Request/response only: `api.respond` with the subpath as the key. Every slice is serialized through a
`BoundedJsonWriter` on the stack, so there is no heap allocation and no multi-frame fragmentation.

| Subpath | Slice | Writer budget | Intended cadence |
| :--- | :--- | :---: | :--- |
| `static` | Identity, firmware, board, boot count, build time | 640 B | Once per connection |
| `live` | Power, bus and system health summary | 512 B | Periodic (1 s focused, 5 s eco) |
| `ota` | Slot, trial countdown, rollback state, `trial_active`, seal reason, Wi-Fi gate verdict and evidence | 512 B | During updates |
| `power` | Rail, dip, noise, calibration | 512 B | On demand |
| `bus` | Bus verdict, baud, error counters | 512 B | On demand |
| `system` | Boot/brownout counts, heap, RSSI, temperature | 512 B | On demand |
| `identity` | Identity strings and the signed factory block for Home Assistant to verify (`id_block` 192 hex chars, `key_id`, `mac`, `id_source`); about 394 B | 640 B | On connect |
| `history` | Other-slot image (slot, status, brand, version, commit, build time, official) and the firmware change detected at this boot (`last_change`, `changed_from_*`, `recipe_cleared` = this boot's commit-time erase); about 380 B worst case | 512 B | On demand |

An unknown subpath returns `{"error": "unknown_subpath", "requested": ...}` and logs a warning. There is
deliberately **no** composite `all` slice.

### 3.4 Periodic Health

`TelemetryStreamer::loop` samples heap, largest block, fragmentation and RSSI every 250 ms into windowed
accumulators, and every `PERIODIC_HEALTH_DUMP_MS` (10 s) commits them into a `SystemHealthTelemetry` record.
The compact one-line form goes into the boot capture while it is still open; the full box goes to the console and,
if the gate is open, to the diagnostic client.

### 3.5 Lifecycle Tokens (`[OPENHVAC:*]` machine lines)

Besides the prose log, the firmware writes one-line, machine-readable markers in the style of `[OPENHVAC:BOOT]`,
`[OPENHVAC:WIFI_ONLINE]` and `[OPENHVAC:HVAC_ONLINE]`. They are the stable interface for tools (the OTA bench recorder
in the jig repo, `openhvac-production: openhvac_production/*`, a human with `grep`): prose may be reworded, these lines may not. Formatter:
`modules/telemetry/lifecycle_tokens.h` (header-only, pure, host-tested in `tests/cpp/test_lifecycle_tokens.cpp`); emitted by
`OpenHVACCore::emit_token()` to the UART0 console and, when a client is connected, to the live TCP diagnostic stream (the TCP
boot capture seals at about 8 KB, before the 30 s commit, so the commit token is the only way to see it over TCP).

Rules: ASCII, one line ending in CR LF, `key=value` pairs separated by single spaces, no space or `=` inside a value
(they become `_`), absent values written as `-` so every line of a kind has the same keys in the same order, and a final
`up_ms=<board uptime in ms>` (lets a reader cross-check the host clock). Buffer 224 bytes (below the 256-byte nano-printf
limit; `SLOTS` alone uses 320, see its row); an over-long line is truncated but still terminated. Written with `console_uart::write`, never `printf("%s")`.

| Token | Keys (in order) | When |
| :--- | :--- | :--- |
| `[OPENHVAC:BOOT]` | `mac rev variant batch efuse_crc signed reset slot sha flash_kb` | start of the banner, every boot (existing) |
| `[OPENHVAC:CHANGE]` | `kind slot from_brand from_version from_commit from_sha up_ms` | every boot, after the banner; `kind=none` when nothing changed; `from_*` are `-` unless `kind` has a previous image. Same facts as the `kind` / `from_*` keys of the `device_boot` event of this boot (WP-ID-1b) |
| `[OPENHVAC:PREV]` | `ended cause stage last_up_ms rst caller up_ms` | every boot, right after `CHANGE` (restart diagnostics, see `system_lifecycle_and_ota.md` 3.4.1). How the PREVIOUS boot ended: `ended` = `power` (cold power-on) | `no_record` (software reset but no usable record, for example the first boot after an OTA from an image without this feature) | `requested` (the firmware announced the restart) | `unnamed_restart` (`esp_restart()` ran, nobody announced it) | `unexplained` (software reset, no `esp_restart()`, no announcement) | `crash` (panic, watchdog, CPU lock-up or brownout) | `other`. `cause` = `slot_swap`, `factory_reset`, `probation_rollback`, `safe_reboot`, `reboot`, `esp_restart_unnamed`, `none`; `stage` = how far the previous boot got (`boot_rom`, `setup_begin`, `rtc_ready`, `slots_inspected`, `banner_started`, `banner_done`, `tokens_done`, `first_loop`, `wifi_online`, `api_connected`, `stable_30s`); `last_up_ms` = its last recorded uptime (at most 1 s old); `rst` = the ROM reset code of THIS boot's core 0 in hex (`0xc` = SW_CPU); `caller` = first PC of an unnamed `esp_restart()` (`0x400d1234`, resolve with addr2line against the previous image's ELF), else `-`. `cause`, `stage` and `last_up_ms` are `-` when no record survived. A bench should flag `ended=unexplained` and `ended=unnamed_restart` (and `crash` outside the failure suite). No `device_boot` key and no contract change. |
| `[OPENHVAC:DEVICE_BOOT]` | `boot_id kind delivered stamped up_ms` | the `device_boot` event was DELIVERED to a subscribed Home Assistant client (once per API connect, so a reconnect repeats it with the same `boot_id`); `stamped=1` on the one delivery that wrote the firmware-history NVS stamp (the first of a boot whose stamp was not current), `0` otherwise. Absent while HA has not received `device_boot` (that absence is the "undelivered" signal) |
| `[OPENHVAC:TRIAL]` | `slot version probation_s boot_count up_ms` | the running image is on OTA probation (new image or swapped-to image) |
| `[OPENHVAC:COMMIT]` | `slot reason wifi_gate uptime_s up_ms` | image sealed VALID: `reason` `probation_passed`, `ota_started` (an update began while on trial; `wifi_gate` is the LIVE verdict at that moment, for example `connected` at 11 s, no longer `no_evidence`), `router_absent`, `credentials_changed`, `setup_ap_ok` |
| `[OPENHVAC:ROLLBACK]` | `failed_slot failed_ver reverted_slot reason count up_ms` | this boot is the result of a rollback (`reason` as in `ota_rollback`, for example `reset_during_trial`). `failed_ver` is the OpenHVAC version of the failed image (headers-only read of its slot, the same value as the SWAP token `target_version`), never the ESPHome version; `unknown` when the slot has no OpenHVAC descriptor |
| `[OPENHVAC:SWAP]` | `state from target target_version reason up_ms` | `state=initiated` (swap starts), `refused` (`reason` `trial_active` or `inactive_slot_invalid`; `from`, `target` and `target_version` are filled like `initiated`: the running slot, the other slot and the OpenHVAC version of the image that sits there, `unknown` without a descriptor), `failed` (after initiated; `reason` `image_verify_failed` or the pre-flight reason) |
| `[OPENHVAC:OTA]` | `state=started on_trial up_ms` / `state=rejected reason found_brand running_brand after_reboot up_ms` / `state=failed stage reason progress_pct up_ms` | an update began (the running image is sealed first when `on_trial=1`); an update was refused (live, and once more after the reboot with `after_reboot=1`); a transfer failed (ESPHome `OTA_ERROR`; `stage` is `auth`, `prepare`, `write`, `verify`, `finish` or `unknown`, `reason` a short code from `ota_failure.h`, `progress_pct` the last percentage seen or `-`) |
| `[OPENHVAC:RECOVERY]` | `state=entered slot unstable_boots reset_reason up_ms` | Safe Recovery entered at boot (`state=cleared` is no longer printed since 2026-12-11: Safe Recovery does not end by itself) |
| `[OPENHVAC:SLOTS]` | `running running_brand running_version running_sha other other_status other_brand other_version other_commit other_sha up_ms` | the running image and what the OTHER OTA slot holds. One settled line at the end of `setup()` (about 1 to 2 s after boot, before the probation gates; the other slot is inspected in `setup()` since WP-ID-1a, so `other_status` is never `pending` on the device); a bench uses `running_brand` to switch its HVAC mock before the gates need replies. Another line only when the kept inspection is overwritten (`other_status=invalid` after a failed swap verify). `running_*` come from the build (`running_sha` = 16 hex chars, the `from_sha` form). `other_status` is the `OtherSlotStatus` name: `pending`, `bootable` (headers valid, not a full verification), `empty`, `invalid`, `condemned` (failed a trial earlier). `other_brand/version/commit/sha` come from the OpenHVAC descriptor of the other slot and are `-` when none was read. This line is longer than the others (about 270 bytes, buffer 320 = `SLOTS_BUF_LEN`; assembled by hand, never through printf). Replaces parsing the banner's `Other Slot` line. |
| `[OPENHVAC:WIFI_ONLINE]`, `[OPENHVAC:HVAC_ONLINE]`, `[OPENHVAC:DEBUG]` | unchanged (existing) | Wi-Fi up, bus link up, verbose toggle |

Banner lines of the restart diagnostics (`BootBanner`, from the immutable snapshot `restart_diag::previous()`): `Reset Reason` keeps its text and
gains the raw codes when the boot ROM reported them, for example `SOFTWARE REBOOT (rst 0xc, cpu0=SW_CPU cpu1=SW_CPU)`; the `[OPENHVAC:BOOT] reset=` field is unchanged.
Every boot prints one `Previous Boot : ended=requested cause=slot_swap stage=stable_30s last_up_ms=30220` line. Only when the previous boot ended
abnormally (`unnamed_restart`, `unexplained`, `crash`) three more lines follow: `Prev Reset Codes` (the ROM codes that ended it and that it began with),
`Prev Callers` (up to three PCs, caller of `esp_restart()` first, or `none recorded`) and `Prev Verdict` (one fixed sentence). Each value stays well below the
256-byte formatting limit (`fputs` + small `snprintf` only).

Examples (one OTA that is sealed, then a rollback boot):

```
[OPENHVAC:BOOT] mac=88:F1:55:93:63:A8 rev=1.0 variant=0 batch=2026-W48 efuse_crc=0x0000 signed=1 reset=SOFTWARE REBOOT slot=ota_1 sha=9a1c0e42 flash_kb=4096
[OPENHVAC:CHANGE] kind=brand_switch slot=ota_1 from_brand=mitsubishi from_version=0.1.0-alpha.6 from_commit=36135aa-dirty from_sha=f358547db6a10904 up_ms=1214
[OPENHVAC:TRIAL] slot=ota_1 version=0.1.0-alpha.1 probation_s=30 boot_count=2 up_ms=1216
[OPENHVAC:COMMIT] slot=ota_1 reason=probation_passed wifi_gate=connected uptime_s=30 up_ms=30012
[OPENHVAC:SLOTS] running=ota_1 running_brand=hisense running_version=0.1.0-alpha.1 running_sha=9a1c0e42b7d35f10 other=ota_0 other_status=bootable other_brand=mitsubishi other_version=0.1.0-alpha.6 other_commit=36135aa-dirty other_sha=f358547db6a10904 up_ms=6310
...
[OPENHVAC:CHANGE] kind=rollback slot=ota_0 from_brand=hisense from_version=0.1.0-alpha.1 from_commit=36135aa-dirty from_sha=9a1c0e42b7d35f10 up_ms=1190
[OPENHVAC:ROLLBACK] failed_slot=ota_1 failed_ver=0.1.0-alpha.1 reverted_slot=ota_0 reason=reset_during_trial count=1 up_ms=1192
```

**Token to Home Assistant event (contract v2, WP-ID-1b).** A bench that correlates the console with the HA event stream maps them like this
(the console line is written when the fact happens; the event arrives when a subscribed client received it, `device_boot` first):

| Token | Home Assistant event / key | Notes |
| :--- | :--- | :--- |
| `CHANGE` | `device_boot.kind` (+ `from_brand`, `from_version`, `from_commit`, `from_sha`) | the old `firmware_changed` event is gone; `kind=none` is now a real value HA receives on every connect |
| `DEVICE_BOOT` | arrival of `device_boot` (`boot_id`) | one line per delivery; the `boot_id` is what HA dedupes on |
| `TRIAL` | `ota_trial_started`; also `device_boot.trial_active=true`, `trial_remaining_s` | unchanged event; `device_boot` repeats the state on every connect |
| `COMMIT` | `flash_stability_sealed`; also `device_boot.seal_reason`, `wifi_gate` | `reason=ota_started` now has the live `wifi_gate` |
| `ROLLBACK` | `ota_rollback` and `device_boot.kind=rollback` | `count` is the number of rollbacks since power-on, every rollback counted once (bootloader rollbacks included) |
| `SWAP` | `ota_slot_swap_initiated`, `slot_swap_refused` | `refused` now carries `from`, `target`, `target_version` |
| `OTA` | `ota_rejected`, `ota_failed` (and `trial_extended` is unrelated: it is the 30 s probation passing without a commit) | `state=started` has no event |
| `RECOVERY` | `safe_recovery_entered` (with `hvac_disabled`) | `state=entered` only; `safe_recovery_cleared` is legacy and no longer sent |
| `SLOTS` | `device_boot.prev_*` | the other slot, now also pushed with every `device_boot` |
| (bus) `HVAC_ONLINE` | `bus_status_changed` (`hvac_online=true`) | `bus_connected` / `bus_disconnected` are gone; one event per transition |

Adding a token or a key is a contract change for those tools: append the key at the END of the line (before `up_ms`), add the
case to `test_lifecycle_tokens.cpp` and update this table and `docs/indepth/ota_bench_cases.md`.

---

## 4. Hardware & Memory Constraints

| Constraint | Budget / Value | Rationale & Enforcement |
| :--- | :--- | :--- |
| **Execution context** | Main loop, cooperative | No blocking call except the bounded connect-time retry (≤ 5 × 10 ms) |
| **Per-tick cost** | ≤ 1 chunk (512 B) or ≤ 2 frames | Pacing keeps the loop tick short even with a slow client |
| **Stack: frame line** | 811 B (`FRAME_LINE_MAX`) + 272 B `HeldFrame` copy during drain | Above the 256 B nano-`vsnprintf` limit **by design**: only the ≤ 40 B header goes through `snprintf`; the hex body is written byte-wise, so no formatted output crosses 256 B |
| **Stack: other** | `char buf[320]` for log lines, `hdr[128]`, `note[128]` | Each uses `snprintf(buf, sizeof(buf), ...)`, then `send`; pre-formatted text is emitted without `printf("%s")` |
| **Static RAM** | `hold_queue_` 16 × 272 B ≈ 4.3 KB, boot zone 8 KB | Resident for the life of the device; no heap |
| **Heap** | None in the diagnostic path | `DiagnosticTagFilter` holds `std::string`/`vector` but is only mutated at setup |
| **NVS / flash writes** | None | Boot capture lives in RAM only |
| **RTC memory** | Not used | The boot capture does **not** survive a reset |
| **Interrupt context** | Unsafe | Nothing here may be called from an ISR |

### Console output rule

Per `AGENTS.md`, pre-formatted buffers go out with `fputs(buf, stdout); fflush(stdout);`, never
`printf("%s", ...)`, because `enable_full_printf: false` caps a formatted output at 256 bytes and overflow aborts.

### Console output path

UART0 used to have two writers: ESPHome's logger (`uart_write_bytes` into the driver TX ring) and our banners/markers
(`fputs(stdout)`, which in VFS polling mode busy-writes the UART FIFO). That produced multi-ten-millisecond loop stalls
("took a long time for an operation") after the `[OPENHVAC:WIFI_ONLINE]` box and the first health box, and an `fputs`
line landing in the middle of a logger line. The path is now:

- **Single writer.** `OpenHVACCore::setup()` calls `console_uart::attach_stdout_to_driver()` first, which runs
  `uart_vfs_dev_use_driver(UART_NUM_0)` (`driver/uart_vfs.h`, IDF 5.5) so `fputs(stdout)` goes through the same driver TX
  ring as the logger. The logger installs that driver in `Logger::pre_setup()` (called from generated `main()` before
  `App.setup()`, and its setup priority `BUS + 500` outranks `HARDWARE`). If the driver is missing the helper leaves
  polling mode and `setup()` logs one warning.
- **4 KB queue.** `logger: tx_buffer_size: 4096` (`yaml/services/common.yaml`) sizes that ring (`uart_driver_install`
  TX buffer). The full health box is about 1.4 KB because box-drawing characters are 3 bytes each, and the trial
  scorecard about 0.9 KB: both fit together, so the writer does not block. A writer that finds the ring full waits for
  the UART (about 87 us per byte at 115200 baud). History: 512 bytes (default), then 2 KB (F-28), 4 KB since 2026-12-02
  (F-30; costs 2,048 B of static DRAM). Price: a crash or power cut can lose more queued text (a full ring is about
  355 ms of output).
- **Flush before reboot.** `console_uart::flush(timeouts::CONSOLE_FLUSH_BEFORE_RESTART_MS)` (400 ms maximum,
  `uart_wait_tx_done`, returns as soon as the console is empty) runs before every OpenHVAC reboot path: the
  OTA-completed guard, `execute_safe_slot_swap`, the probation rollback
  (`esp_ota_mark_app_invalid_rollback_and_reboot()`), the `factory_reset` restart, and
  `OpenHVACCore::on_safe_shutdown()` / `on_shutdown()`, which ESPHome runs for the restart button, API reboot and OTA
  `App.safe_reboot()`. Panics and watchdog resets do not flush.
- **Health box pacing (F-30).** The health box is not shortened. `HealthPacer` (`modules/utils/health_pacer.h`, pure)
  delays the box by `CONSOLE_DRAIN_HOLDOFF_MS` (1 s, about 11 KB of drain at 115200 baud) whenever
  `BootQualifier::log_scorecard()` has just printed (`consume_scorecard_printed()`), then the 10 s cadence continues from
  the moment the box printed. This only covers scorecard-first. When the box prints just before the commit scorecard,
  the pacer does nothing and the 4 KB ring holds both (with 2 KB this order gave a long loop pass at the trial commit).
- **Cosmetics (WP-OTA-2).** Scorecard Gate 5 reads `PASS (connected)`; the scan evidence (APs seen, own SSID, last
  reason) is printed only when there is no link. The health box Wi-Fi line excludes the `-127` not-connected samples from
  Min / Max / Avg and reads `n/a (not connected in this window)` when a window has no connected sample. The boot banner
  prints `pending` for the values measured after its first print (Initial RSSI and association time, Post-RF and Dip, HVAC
  response time); the same banner printed later (diag connect) shows the real numbers, and the jig tokens are unchanged.
  The `Other Slot` line ends with `(headers only)` (see `system_lifecycle_and_ota.md` 3.3).
- **Sniffer frames stay whole.** The HVAC bytes reach the core through ESPHome's uart `debug:` hook (`after: timeout 50ms`),
  which flushes its buffer when 50 ms of main-loop time pass without a new byte. When the loop stalls between two pieces
  of one frame (found at the boot-log replay to live hand-over: a 22-byte frame appeared as 19 B + 3 B), the first piece is
  flushed early. `RxFrameCoalescer` (`modules/telemetry/rx_frame_coalescer.h`, pure) joins chunks of the same direction
  that follow within 15 ms of loop time (cap 256 bytes) into one frame before the flight log and the sniffer; a direction
  change, a longer gap or a full buffer ends the frame, and `TelemetryStreamer::loop()` ticks it. Cost: up to 16 ms of
  extra latency on a sniffer line, 280 bytes of RAM.
- **Probe (removed).** The temporary `openhvac.perf` timing probe (`ConsoleTimingProbe`) was validated on the board (3-6 ms per
  console-heavy call) and removed in WP-OTA-2c.
- **Diag stream text (WP-OTA-2c).** The uart `debug:` flush size is the substitution `hvac_debug_bytes` (256, in
  `yaml/services/common.yaml`, referenced by every brand): 32 split an 82-byte Hisense reply into pieces the coalescer could not
  rejoin. Log lines clipped for the diag TCP client end on a UTF-8 character boundary (`utils/utf8_safe.h`); the live path
  copies the message with `memcpy` after a short `snprintf` prefix, so the ~270-byte health box border arrives whole.

---

## 5. Public API Specification & Usage

### 5.1 Orchestration (called by `OpenHVACCore`)

```cpp
// setup(): wires the orchestrator to the server and flight log
void TelemetryStreamer::setup(DiagServer *diag);

// every cooperative tick: orchestrator pacing + 250 ms sampling + 10 s health
void TelemetryStreamer::loop(uint32_t now, OpenHVACCore &core);

// DiagServer on_connect callback
void TelemetryStreamer::on_diag_connect(const OpenHVACCore &core);
```

### 5.2 Producer entrypoints

```cpp
// Bus frames: recorded in the boot capture, then held or sent live
void TelemetryStreamer::on_bus_frame(uint32_t ts_ms, const char *dir, const uint8_t *data, size_t len);

// THE gate for every other live write. Returns nullptr when no client or replay is running.
DiagServer *live = telemetry.live_diag();
if (live != nullptr) {
  live->send(buf);
}
```

Rule for new producers: **never** call `diag_server.send()` directly from application code; always go through
`live_diag()` (or `DiagOrchestrator::post_line`). A direct write during replay lands in the middle of a 512-byte
boot-log chunk.

### 5.3 YAML integration

```yaml
# yaml/services/common.yaml: runtime verbose toggle (also raises the ESPHome logger level)
api:
  services:
    - service: set_verbose_debug
      variables:
        enable: bool
      then:
        - lambda: 'id(core_system)->telemetry().set_verbose_debug(enable);'

# yaml/brands/<brand>.yaml: library log tags admitted into the diagnostic stream
# (yaml/services/core.yaml forwards it as `diagnostic_tags: "${hvac_diagnostic_tags}"`)
substitutions:
  hvac_diagnostic_tags: "CN105,CN105_CONN,FSM,STATUS"
```

```bash
nc <device-ip> 8888        # unit without a key: connect; type q or Ctrl+C to disconnect
python build.py --sniff <device-ip>   # also keyed units (OPENHVAC_NOISE_PSK)
```

---

## 6. Known Decoupling Opportunities & Future Improvements

- **Gated non-frame lines are counted, not queued.** If engineers need every log line across the replay window,
  a small line queue (or replaying the tail of the boot capture) would be required. The current trade-off is
  documented in §2.3 on purpose.
- **Boot zone is RAM-only.** A crash loses the capture. Moving it to RTC slow memory would survive warm resets, at
  the cost of a validity/CRC header and a smaller buffer.
- **Float timestamps in `FlightLogBuffer`.** Boot-capture lines still format `timestamp_ms / 1000.0f`; harmless
  inside the 120 s window but inconsistent with the live frame formatter.
- **`BootBanner` is reached through a lambda** from `TelemetryStreamer::on_diag_connect`. A tiny `IBannerSource`
  interface would remove the dependency on `OpenHVACCore` from the telemetry directory.
- **Test seam.** Behavior is covered by `tests/cpp/test_diag_orchestrator.cpp` through the mock in
  `tests/cpp/stubs/diag_server_mock.{h,cpp}`, which scripts partial accepts, a full TCP window and a fatal error.
  The real socket paths (`send`, `send_chunk_nonblocking`) can only be exercised on hardware.
