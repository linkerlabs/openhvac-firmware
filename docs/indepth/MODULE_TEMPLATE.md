# Module Specification Template: <ModuleName>

> **Standardized Module Documentation Template for OpenHVAC Firmware**  
> *All architectural and module documentation in this repository must follow this structure.*

---

## 1. Domain Identity & Bounded Context

| Attribute | Specification |
| :--- | :--- |
| **Module Name** | `<ModuleName>` (e.g. `BusMonitor`, `SystemLifecycle`) |
| **Header File** | `components/openhvac_core/modules/<module_name>.h` |
| **Source File** | `components/openhvac_core/modules/<module_name>.cpp` |
| **Domain Scope** | `<Domain>` (e.g. *Physical Comm Bus*, *Silicon Identity*, *Observability*) |
| **Mediator Accessor** | `core.<accessor>()` (e.g. `core.bus()`, `core.lifecycle()`) |
| **Primary Consumer(s)** | `<Who calls this module>` (e.g. `OpenHVACCore`, YAML lambdas, Home Assistant) |

### 1.1 Architectural Purpose
*A concise, high-level summary explaining **why** this module exists, its single responsibility within Clean Architecture, and the hardware/business problem it solves.*

### 1.2 Boundary Guardrails (What It Owns vs. What It Must NOT Touch)
- **Strictly Owns**:
  - *List of resources, state variables, hardware registers, and algorithmic operations owned solely by this module.*
- **Strictly Delegated / Out of Bounds**:
  - *List of responsibilities that belong to other domains and must never be implemented inside this module (e.g. direct console formatting, global state mutation, network socket polling).*

---

## 2. Architecture & State Model

### 2.1 Component Architecture Diagram
*A Mermaid diagram illustrating the module's internal structure, encapsulated members, and external interfaces.*

```mermaid
classDiagram
    class ModuleName {
        -MemberType state_
        -MemberType counter_
        +setup() void
        +loop() void
        +get_state() StateType
    }
    class ExternalDependency {
        +query_data() DataType
    }
    ModuleName --> ExternalDependency : Observes / Delegates
```

### 2.2 Lifecycle & State Machine
*If the module implements an internal state machine (e.g. `BusState`, `LifecycleState`), document its transition triggers and invariants.*

```mermaid
stateDiagram-v2
    [*] --> STATE_A : Reset / Boot
    STATE_A --> STATE_B : Condition Trigger
    STATE_B --> STATE_C : Threshold Met
    STATE_C --> STATE_B : Fault Detected
```

| State Name | Entry Condition | Normal Behavior | Exit / Transition Trigger |
| :--- | :--- | :--- | :--- |
| `STATE_A` | Boot initialization | Hardware setup | Condition met |
| `STATE_B` | Normal operation | Polling & observation | Fault or timeout |

---

## 3. Component Interaction & Mechanics

### 3.1 Sequence & Event Flow
*Sequence diagram documenting how this module interacts with the Core Orchestrator, physical hardware, and peer subsystems during normal execution and edge cases.*

```mermaid
sequenceDiagram
    autonumber
    participant Core as OpenHVACCore (Orchestrator)
    participant Mod as ModuleName
    participant HW as Hardware / Driver

    Core->>Mod: setup()
    Mod->>HW: Initialize registers / read NVS
    loop Cooperative Loop Tick
        Core->>Mod: loop(now)
        Mod->>HW: Poll hardware / check flags
        alt Threshold Tripped
            Mod-->>Core: State transition / notification
        end
    end
```

### 3.2 Key Algorithmic Mechanics
*Detailed technical explanation of core algorithms, rate limiters, filtering techniques, or self-healing mechanisms implemented in the module.*

---

## 4. Hardware & Memory Constraints

| Constraint | Budget / Value | Rationale & Safety Enforcements |
| :--- | :--- | :--- |
| **Execution Context** | Main Loop / Cooperative | *Zero blocking calls; execution must complete in < 2ms.* |
| **Stack Allocation** | *X bytes* | *Strict adherence to ESP-IDF nano-format stack constraints (< 256B).* |
| **Heap Utilization** | Zero / Minimal | *All buffers fixed-size at compile time; no dynamic resizing.* |
| **NVS / Flash Writes** | *None / Rate-limited* | *Protection against SPI flash wear-out during cycling.* |
| **RTC Memory** | *Yes / No* | *Survives warm resets and brownouts.* |
| **Interrupt Context** | Safe / Unsafe | *Must not invoke FreeRTOS or heap functions if called from ISR.* |

---

## 5. Public API Specification & Usage

### 5.1 Core Orchestration Methods
```cpp
// Called strictly by OpenHVACCore::setup() during boot
void setup();

// Called strictly by OpenHVACCore::loop() on every cooperative cycle
void loop(uint32_t now);
```

### 5.2 Subsystem Mediators & Accessors
```cpp
// Queries current domain status without side effects
StatusType get_status() const;
```

### 5.3 YAML Lambda Integration Example
```yaml
# Example usage in yaml/services/core.yaml
sensor:
  - platform: template
    name: "Module Health Metric"
    lambda: |-
      return id(core_system)-><accessor>().get_status();
```

---

## 6. Known Decoupling Opportunities & Future Improvements

*An honest architectural evaluation identifying any remaining coupling, code smells, or areas for further domain isolation.*
- **Current Coupling Smell**: *Identify any cross-module references or back-pointers.*
- **Proposed Decoupling Target**: *Concrete architecture to achieve 100% boundary isolation in future iterations.*
