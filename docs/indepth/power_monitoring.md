# Module Specification: Power Monitoring

> `PowerMonitor` and its three zero-allocation primitives: `DcSignalFilter`, `TransientValleyDetector`,
> `AnalogNoiseAnalyzer`. Follows [`MODULE_TEMPLATE.md`](MODULE_TEMPLATE.md).
> Board constants come from [`hardware_identity_and_provisioning.md`](hardware_identity_and_provisioning.md).

---

## 1. Domain Identity & Bounded Context

| Attribute | Specification |
| :--- | :--- |
| **Module Names** | `PowerMonitor`, `DcSignalFilter`, `TransientValleyDetector`, `AnalogNoiseAnalyzer<N>` |
| **Source Directory** | `components/openhvac_core/modules/power/` |
| **Domain Scope** | Supply-rail measurement and health classification |
| **Mediator Accessor** | `core.power()` |
| **Primary Consumers** | `OpenHVACCore` (`is_hardware_safe()`, LED), `SystemEvaluator` (power verdict), `TelemetryStreamer` (health block), `EventDispatcher` (via `as_event()`), YAML sensor |
| **Tests** | `tests/cpp/test_power_monitor.cpp` (12 tests, exercises all three primitives) |

### 1.1 Architectural Purpose

Brownouts and Wi-Fi power-amplifier sags are the main non-software cause of unstable boots. The monitor samples the
supply rail through the ADC, separates three questions, and answers each with a small dedicated primitive:

| Question | Primitive | Output |
| :--- | :--- | :--- |
| What is the steady DC voltage? | `DcSignalFilter` (single-pole IIR, alpha 0.25) | Smoothed volts |
| How far did it sag below the cold-boot baseline? | `TransientValleyDetector` | Largest dip in mV, cold and post-RF voltages |
| Is the sensor connected at all? | `AnalogNoiseAnalyzer` (8-sample window) | Peak-to-peak spread and 500 mV crossings |

### 1.2 Boundary Guardrails

- **Strictly owns**
  - ADC conversion to rail volts using the active `BoardProfile` (pin, divider, limits).
  - The rail state machine (`PowerRailState`) and the windowed voltage statistics.
  - Driving the optional level-shifter enable pin high at setup (`shifter_en_pin >= 0`; `-1` on both current revisions).
- **Strictly delegated / out of bounds**
  - Which pin, divider and limits apply: `BoardProfile` (resolved by `HardwareIdentity`).
  - Turning a fault into a user-visible event: `EventDispatcher` debounces and emits.
  - The aggregate "power verdict" string: `SystemEvaluator`.
  - Reacting to a fault (LED pattern, hardware-safe flag): `OpenHVACCore` / `StatusLedManager`.

---

## 2. Architecture & State Model

### 2.1 Component Architecture

```mermaid
classDiagram
    class PowerMonitor {
        -BoardProfile *hw_
        -PowerRailState state_
        -float instantaneous_voltage_
        +setup(hw)
        +loop()
        +sample_voltage() float
        +sample_post_rf()
        +process_sample_mv(mv)
        +get_state() PowerRailState
        +is_fault() bool
        +as_event() PowerFaultEvent
    }
    class DcSignalFilter {
        +update(v)
        +get() float
    }
    class TransientValleyDetector {
        +set_baseline(mv)
        +sample(mv)
        +record_post_rf(v)
        +get_max_dip_mv() int16
    }
    class AnalogNoiseAnalyzer {
        +push(mv, threshold)
        +get_peak_to_peak_spread() uint16
        +is_floating() bool
    }
    class WindowedMetric~float~ {
        +record(v)
        +commit_window()
    }
    PowerMonitor *-- DcSignalFilter
    PowerMonitor *-- TransientValleyDetector
    PowerMonitor *-- AnalogNoiseAnalyzer
    PowerMonitor *-- WindowedMetric
```

`PowerMonitor` is statically asserted to be trivially destructible and at most 128 bytes on ESP32 (144 on host), so
it can never start allocating without failing the build.

### 2.2 Rail State Machine (`PowerRailState`)

Evaluated after every sample, first match wins:

```mermaid
flowchart TD
    A[DC filter initialized?] -- no --> N[NOMINAL]
    A -- yes --> B{noise spread > 250 mV<br/>or crossings >= 3<br/>AND DC < 1.8 V}
    B -- yes --> F[SENSOR_FLOATING]
    B -- no --> C{DC < 0.4 V}
    C -- yes --> U[UNPOWERED]
    C -- no --> D{DC < min operating V}
    D -- yes --> BR[BROWNOUT]
    D -- no --> E{DC > max operating V}
    E -- yes --> OV[OVERVOLTAGE]
    E -- no --> N2[NOMINAL<br/>crossing counter reset]
```

| State | Telemetry key | Condition |
| :--- | :--- | :--- |
| `NOMINAL` | `nominal` | Within the profile's operating window |
| `BROWNOUT` | `undervoltage` | Below `min_operating_v` (3.0 V for Rev 1.0) |
| `OVERVOLTAGE` | `overvoltage` | Above `max_operating_v` (3.6 V for Rev 1.0) |
| `UNPOWERED` | `unpowered` | Below 0.4 V with low noise |
| `SENSOR_FLOATING` | `sensor_floating` | ADC pin looks unconnected: noisy and low |

`is_fault()` is true for every state except `NOMINAL`. Any fault makes `OpenHVACCore::is_hardware_safe()` false.

---

## 3. Component Interaction & Mechanics

### 3.1 Sampling Flow

```mermaid
sequenceDiagram
    autonumber
    participant Core as OpenHVACCore
    participant PM as PowerMonitor
    participant HAL as openhvac_adc_sample_mv
    participant TS as TelemetryStreamer
    participant EV as EventDispatcher

    Core->>PM: setup(profile)
    PM->>HAL: sample (cold boot, before Wi-Fi)
    PM->>PM: set_baseline(v_cold)
    loop every cooperative tick
        Core->>PM: loop() -> sample_voltage()
        PM->>HAL: raw pin mV
        PM->>PM: rail_mV = pin_mV * divider
        PM->>PM: valley, noise, IIR filter, window, classify
        Core->>EV: dispatch_power_fault(as_event()), debounced by EventDispatcher
    end
    Core->>PM: sample_post_rf() once, right after Wi-Fi associates
    TS->>PM: commit_voltage_window() every 10 s
```

### 3.2 Key Mechanics

- **Scaling.** `rail_mV = raw_pin_mV * divider_ratio` (2.0 on Rev 1.0). `openhvac_adc_sample_mv` applies the ESP32
  ADC calibration scheme where the IDF supports it.
- **Cold baseline.** `setup()` takes the first sample before Wi-Fi starts and stores it as the baseline. If the baseline
  is still zero, the valley detector adopts the first sample of at least 1000 mV.
- **Sag latch.** `max_dip_mv` is the largest `baseline - sample` seen since boot. The one-shot post-RF sample also
  feeds it, so the Wi-Fi association dip is captured. It never decays; it resets only with `reset()`.
- **Sag warning.** `SystemEvaluator` reports `rf_sag_warning` when `max_dip_mv > thresholds::RF_SAG_WARNING_MV` (250 mV)
  and `brownout_risk` when `is_fault()`; otherwise `nominal`.
- **Floating detection.** A disconnected ADC input wanders. More than 250 mV of spread in the 8-sample window, or
  at least 3 crossings of the 500 mV boundary, marks it as floating only when the DC level is also below 1.8 V.
- **Windowed statistics.** A `WindowedMetric<float>` accumulates min/max/avg/last; `commit_window()` is called by the
  10 s health block, so the console and telemetry show a stable summary rather than instantaneous noise.

---

## 4. Hardware & Memory Constraints

| Constraint | Budget / Value | Rationale |
| :--- | :--- | :--- |
| **Execution context** | Main loop, cooperative | One ADC read plus a handful of arithmetic operations per tick |
| **Footprint** | `sizeof(PowerMonitor) <= 128` B (ESP32) | `static_assert` in `power_monitor.h` |
| **Heap** | None | All primitives are trivially destructible, fixed arrays |
| **ADC pin** | `GPIO33` on Rev 1.0 (ADC1, 2x divider, 0.1 uF filter cap) | ADC1 stays usable while Wi-Fi is on |
| **NVS / flash** | None | Nothing is persisted |
| **RTC memory** | None | Counters of brownout *resets* live in `SystemLifecycle` |
| **Interrupt context** | Unsafe | ADC driver and float math |

---

## 5. Public API Specification & Usage

```cpp
void  PowerMonitor::setup(const BoardProfile *hw);   // boot: samples cold baseline, enables shifter pin
void  PowerMonitor::loop();                          // every tick
float PowerMonitor::sample_voltage();                // also callable from YAML
void  PowerMonitor::sample_post_rf();                // once, after Wi-Fi association

PowerRailState PowerMonitor::get_state() const;
bool           PowerMonitor::is_fault() const;
const char    *PowerMonitor::get_health_summary() const;   // human text, profile-aware
int16_t        PowerMonitor::get_max_dip_mv() const;
uint16_t       PowerMonitor::get_cold_voltage_mv() const;
uint16_t       PowerMonitor::get_post_rf_voltage_mv() const;
PowerFaultEvent PowerMonitor::as_event() const;
```

```yaml
# yaml/services/core.yaml
sensor:
  - platform: template
    name: "Power Supply Voltage"
    device_class: voltage
    update_interval: 30s
    lambda: 'return id(core_system)->power().sample_voltage();'
```

Thresholds and filter tuning live in `power_constants.h` (filter alpha, window size, crossing and noise limits, dead-rail
level) and the verdict thresholds in `openhvac_config.h` (`thresholds::RF_SAG_WARNING_MV`).

---

## 6. Known Decoupling Opportunities & Future Improvements

- **Extra sample from the sensor.** The 30 s Home Assistant sensor calls `sample_voltage()`, which feeds the same filter
  and window as the loop tick. Harmless, but it makes the sample cadence depend on whether the sensor is enabled;
  `get_last_voltage()` would be a read-only alternative for the sensor.
- **Self-calibration is not wired in.** `PowerMonitor` ignores any calibrated divider; see the calibration finding in
  [`hardware_identity_and_provisioning.md`](hardware_identity_and_provisioning.md) §6.
- **Sag latch has no decay or reset service.** One early Wi-Fi dip keeps `rf_sag_warning` set until reboot. A
  timed or explicit reset would make it a live indicator.
- **Rev 1.1 behavior is untested on hardware.** The table entry (VIN sense on `GPIO36`, 4.2 V to 24 V window) is covered
  by host tests only.
- **Float math on the loop path.** Acceptable at current cadence; if the loop tick is ever sped up, move the filter to
  fixed-point.
