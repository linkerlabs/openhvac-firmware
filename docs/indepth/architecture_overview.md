# OpenHVAC Firmware Architecture Overview

> **Deep-Dive Architectural Guide for the OpenHVAC C++ Core Subsystems**  
> *Target: High-reliability, commercial open-source smart HVAC controller platform on ESP32.*

---

## 1. Architectural Philosophy: The Pure Mediator & Orchestrator

The OpenHVAC firmware architecture is structured around **Clean Architecture**, **Domain-Driven Design (DDD)**, and **Strict Decoupling**.

In traditional embedded and ESPHome projects, the central component frequently degenerates into an unmaintainable "God Object" holding global states, hardware pointers, formatting routines, and pass-through wrappers.

OpenHVAC enforces a strict architectural boundary:
1. **The Core Component (`OpenHVACCore`) is exclusively an Orchestrator and Mediator**:
   - **Orchestration**: Owns subsystem initialization order in `setup()` and cooperative tick dispatching in `loop()`.
   - **Mediation**: Encapsulates 7 specialized subsystems as private members and exposes clean, typed reference accessors (`core.power()`, `core.bus()`, `core.diag()`, `core.telemetry()`, `core.ota()`, `core.identity()`, `core.lifecycle()`).
   - **Zero Pointer Caching**: Holds zero raw component pointers (`uart_`, `climate_`, `hw_`) and zero heap strings.
   - **Zero Pass-Through Facades**: Holds zero forwarding wrappers duplicating subsystem functionality.
2. **Subsystems are Autonomous Domain Bounded Contexts**:
   - Each module owns its internal data structures, state machines, and hardware registers.
   - Modules communicate across clear interfaces rather than mutating each other's internals.

```mermaid
graph TD
    subgraph Core ["OpenHVACCore (Pure Mediator & Orchestrator - 65 Lines)"]
        Setup["setup() : Ordered Boot Sequencing"]
        Loop["loop() : Cooperative Tick Dispatch"]
    end

    subgraph Subsystems ["Autonomous Subsystem Domains"]
        PWR["power() : PowerMonitor"]
        BUS["bus() : BusMonitor"]
        DIAG["diag() : DiagServer"]
        TELEM["telemetry() : TelemetryStreamer"]
        OTA["ota() : OtaSlotManager"]
        ID["identity() : HardwareIdentity"]
        LC["lifecycle() : SystemLifecycle"]
    end

    subgraph External ["External Planes & Hardware"]
        HW_UART["Physical HVAC UART Bus (GPIO16/17)"]
        HW_ADC["Analog Rail Monitor (GPIO33)"]
        HW_LED["Status Indicator (GPIO2)"]
        HW_RTC["Silicon RTC Memory & Reset Controller"]
        NET_TCP["Diagnostic Client (Port 8888)"]
        HA_API["Home Assistant Native API (Port 6053)"]
        YAML_LAMBDA["ESPHome YAML Lambdas"]
    end

    Core --> PWR
    Core --> BUS
    Core --> DIAG
    Core --> TELEM
    Core --> OTA
    Core --> ID
    Core --> LC

    PWR --> HW_ADC
    BUS --> HW_UART
    DIAG --> NET_TCP
    TELEM --> HA_API
    LC --> HW_RTC
    LC --> HW_LED
    YAML_LAMBDA -.-> Core
```

---

## 2. Bounded Context Map

The OpenHVAC C++ firmware is partitioned into four major bounded contexts:

| Bounded Context | Primary Modules | Domain Invariant & Responsibility |
| :--- | :--- | :--- |
| **1. Silicon & Hardware Identity** | `HardwareIdentity`, `BoardResolver`, `FactoryData`, `ProvisioningGuard`, `PowerMonitor` | Guarantees hardware safety before booting. Reads OTP eFuse and factory NVS (`0x3FF000`). Enforces universal hardware profile matching. Monitors 3.3V power rails and drives level-shifter enables. |
| **2. Physical HVAC Bus & Protocol** | `BusMonitor`, `HvacConfigManager`, `HvacProtocolConfig` | Physical UART hardware interface. Dynamic recipe management (baud/parity/stop bits/inversion) committed to NVS. Autonomous polarity self-healing and framing error watchdog. |
| **3. Lifecycle & Failsafe Rollback** | `SystemLifecycle`, `OtaSlotManager`, `ProvisioningGuard` | Silicon boot counting in RTC RAM, brownout tracking, and 30-second stability qualification. Dual-OTA slot safety inspection, anti-rollback enforcement, and crash-loop recovery. |
| **4. Observability & Diagnostics** | `TelemetryStreamer`, `DiagServer`, `BootBanner`, `FlightLogBuffer`, `DiagnosticTagFilter`, `DiagnosticTelemetrySnapshot`, `system_info` | High-frequency bus sniffing and flight recording. Out-of-band TCP diagnostic server (port 8888). Direct Home Assistant telemetry event streaming. Console banner emission via `fputs`. |

---

## 3. High-Level Subsystem Topology & Interactions

```mermaid
sequenceDiagram
    autonumber
    participant Core as OpenHVACCore
    participant LC as SystemLifecycle
    participant ID as HardwareIdentity
    participant PG as ProvisioningGuard
    participant PWR as PowerMonitor
    participant BUS as BusMonitor
    participant TELEM as TelemetryStreamer
    participant BANNER as BootBanner

    Note over Core,BANNER: Phase 1: Boot Orchestration (setup)
    Core->>LC: setup(status_led, current_mode)
    Note over LC: Decodes reset reason & evaluates BOOT-pin window (500ms)
    Core->>ID: resolve()
    Note over ID: Reads eFuse BLK3 & 0x3FF000 Factory Data -> matches Rainbow Table
    Core->>PG: halt_if_unprovisioned(status_led)
    Note over PG: Stalls safely if silicon has no cryptographic identity
    Core->>PWR: setup(hw_profile)
    Note over PWR: Initializes ADC & samples cold rail voltage (V_cold)
    Core->>BUS: setup(core)
    Note over BUS: Applies NVS protocol recipe to UART2 registers
    Core->>TELEM: setup(core)
    Note over TELEM: Hooks climate state & logger interceptors
    Core->>BANNER: dump(core, nullptr)
    Note over BANNER: Emits cold boot banner over UART0

    Note over Core,BANNER: Phase 2: Cooperative Runtime (loop)
    loop Cooperative Loop Tick
        Core->>LC: loop(now, core)
        Note over LC: Loop profiling, Wi-Fi RF dip capture, 30s stability qualification
        Core->>BUS: loop(boot_time)
        Note over BUS: Polls UART hardware flags & triggers auto-polarity if needed
        Core->>TELEM: loop(now, core)
        Note over TELEM: Periodic health telemetry when verbose debug is enabled
    end
```

---

## 4. Subsystem Interaction Matrix

| Subsystem | Calls Into | Called By | Shared State / Coupling |
| :--- | :--- | :--- | :--- |
| **`OpenHVACCore`** | All 7 subsystems | ESPHome runtime (`Component`) | Holds member instances; mediates accessors. |
| **`HardwareIdentity`** | `BoardResolver`, `FactoryData` | `OpenHVACCore`, `SystemLifecycle`, `DiagnosticTelemetrySnapshot`, YAML | Owns `BoardProfile` pointer and PCB revision strings. |
| **`PowerMonitor`** | `openhvac_hal` (ADC) | `OpenHVACCore`, `SystemLifecycle`, `DiagnosticTelemetrySnapshot`, YAML | Measures supply voltage against hardware profile limits. |
| **`BusMonitor`** | `HvacConfigManager`, ESP32 UART LL | `OpenHVACCore`, `DiagServer`, `TelemetryStreamer`, YAML | Holds protocol recipe; buffers sniffer frames; interacts with `core_` pointer. |
| **`SystemLifecycle`** | ESP-IDF OTA API, RTC RAM, `PowerMonitor` | `OpenHVACCore`, `BusMonitor`, `TelemetryStreamer`, YAML | Manages RTC boot counters and 30-second stability trial latch. |
| **`OtaSlotManager`** | ESP-IDF OTA & Image API, `SystemLifecycle` | `OpenHVACCore`, YAML lambdas | Inspects inactive flash partition; coordinates slot swaps. |
| **`DiagServer`** | LwIP TCP Sockets | `OpenHVACCore`, `BusMonitor`, `TelemetryStreamer` | Out-of-band TCP server streaming sniffer frames and flight logs. |
| **`TelemetryStreamer`** | `FlightLogBuffer`, `DiagnosticTagFilter`, Home Assistant API | `OpenHVACCore`, `BusMonitor`, YAML | Intercepts logger tags, captures climate state, streams telemetry events. |

---

## 5. Architectural Invariants & Safety Guardrails

1. **Deterministic Static Allocation**:
   - Zero heap fragmentation during steady-state operation.
   - Ring buffers (`FlightLogBuffer`, sniffer frames in `BusMonitor`) are allocated with fixed bounds at compile time.
2. **ESP-IDF Nano-Format Safety (`fputs` Enforcement)**:
   - All multi-line banners, cold boot tokens, and formatted telemetry are emitted via `fputs(str, stdout); fflush(stdout);` to bypass the 256-byte stack limit of ESP-IDF's minimal `vsnprintf`.
3. **Silicon Protection (Fail-Fast Gate)**:
   - If a board lacks valid provisioning in eFuse or Factory Data sector (`0x3FF000`), `ProvisioningGuard::halt_if_unprovisioned()` immediately suspends execution with a 1Hz safe blink pattern, protecting external hardware and level shifters.
4. **Autonomous Polarity Healing**:
   - If an inverted HVAC connection (e.g. Hisense) causes excessive framing errors within the initial grace window, `BusMonitor` autonomously toggles UART polarity and commits the recipe to user NVS without requiring manual user intervention.
5. **Anti-Rollback Dual-Slot OTA**:
   - New firmware boots in trial mode. If it reboots or crashes twice before 30 seconds of stable runtime, `SystemLifecycle` automatically condemns the slot and rolls back to the previous stable partition.
