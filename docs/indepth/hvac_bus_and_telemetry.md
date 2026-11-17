# HVAC Comm Bus, Observability & Diagnostic Architecture

> **In-Depth Technical Guide for HVAC Bus Monitoring, Dynamic Recipes, and Observability Pipeline**  
> *Subsystems: `BusMonitor`, `HvacConfigManager`, `DiagServer`, `TelemetryStreamer`, `FlightLogBuffer`, `DiagnosticTagFilter`*

---

## 1. Domain Identity & Bounded Context

This bounded context encompasses the physical HVAC communication bus and the comprehensive observability pipeline:
- **Physical HVAC Bus**: Direct interfacing with the air conditioner indoor unit via UART2 (`GPIO16` RX, `GPIO17` TX).
- **Dynamic Recipe Engine**: Runtime modification of baud rate, parity, stop bits, and signal inversion persisted in NVS.
- **Autonomous Self-Healing**: Real-time detection of bus polarity inversion (e.g. Hisense) and automatic hardware inversion.
- **Observability Pipeline**: High-frequency frame snooping, dual-zone flight recording, out-of-band TCP telemetry, and Home Assistant event emission.

```mermaid
graph TD
    subgraph PhysicalHW ["Physical HVAC Hardware & Bus"]
        AC_UNIT["Indoor AC Unit (CN105 / Comm Port)"]
        UART2_HW["ESP32 Hardware UART2 (GPIO16/17)"]
        LEVEL_SHIFTER["Level Shifter (3.3V <-> 5V/12V)"]
    end

    subgraph BusDomain ["Bus Control Subsystem"]
        BM["BusMonitor"]
        CFG["HvacConfigManager"]
        NVS_RECIPE["NVS 'hvac_cfg' (32-Byte Atomic Record)"]
    end

    subgraph ObservabilityDomain ["Observability & Diagnostic Pipeline"]
        TS["TelemetryStreamer"]
        TAGS["DiagnosticTagFilter"]
        FLOG["FlightLogBuffer (Boot Zone + Rolling FIFO)"]
        DIAG["DiagServer (TCP Port 8888)"]
        HA["Home Assistant Native API (Port 6053)"]
    end

    AC_UNIT <--> LEVEL_SHIFTER
    LEVEL_SHIFTER <--> UART2_HW
    UART2_HW <--> BM
    BM <--> CFG
    CFG <--> NVS_RECIPE

    BM -- Snoop Frames --> TS
    BM -- Snoop Frames --> DIAG
    TS --> FLOG
    TS --> TAGS
    TS --> HA
    FLOG --> DIAG
```

---

## 2. Physical HVAC Bus & Hardware Control

### 2.1 Hardware Architecture & Low-Level Drivers
The ESP32 communicates with the HVAC bus using **UART2**:
- `GPIO16`: UART2 RX (normal biased via level shifter).
- `GPIO17`: UART2 TX (normal biased via level shifter).
- **ESP-IDF Low-Level Driver**: `BusMonitor` interacts directly with ESP32 UART low-level registers via `UART_LL_GET_HW(uart_port_)` to inspect raw interrupt status masks (`UART_INTR_FRAM_ERR`, `UART_INTR_PARITY_ERR`, `UART_INTR_BRK_DET`, `UART_INTR_RXFIFO_OVF`) without allowing the IDF driver to swallow hardware error flags.

### 2.2 Bus State Machine (`BusState`)

```mermaid
stateDiagram-v2
    [*] --> BOOT_GRACE : Setup (UART2 Configured)
    BOOT_GRACE --> SYNCED_ACTIVE : First Valid RX Activity
    BOOT_GRACE --> AUTO_HEALING_POLARITY : Framing Errors > 3 within 10s
    AUTO_HEALING_POLARITY --> SYNCED_ACTIVE : Polarity Inverted & RX Detected
    SYNCED_ACTIVE --> CABLE_DISCONNECTED : Inactivity > 20s
    CABLE_DISCONNECTED --> SYNCED_ACTIVE : RX Activity Resumes
```

| State | Name | Description |
| :--- | :--- | :--- |
| `0` | `BOOT_GRACE` | Cold boot window (first 10–30s) allowing AC unit to power on and initialize. |
| `1` | `SYNCED_ACTIVE` | Bus is actively exchanging frames with the indoor unit. |
| `2` | `AUTO_HEALING_POLARITY`| Excessive framing errors detected; UART line inversion has been toggled in hardware. |
| `3` | `CABLE_DISCONNECTED` | Bus has been silent for $> 20\text{s}$; cable alert triggered in Home Assistant. |

### 2.3 Autonomous Polarity Self-Healing Watchdog
Certain HVAC brands (e.g. Hisense) utilize inverted UART line signaling. If an installer connects an inverted unit:
1. `BusMonitor::poll()` collects hardware framing errors.
2. In `BusMonitor::loop()`, `is_polarity_inverted()` evaluates:
   - Is uptime within the grace period ($\le 10\text{s}$)?
   - Are framing errors $\ge 3$?
   - Is activity count 0?
3. If true, `BusMonitor` **autonomously inverts UART RX and TX line polarity** via `HvacConfigManager::apply_inversion()`, commits the inverted recipe to user NVS, and flags `BusState::AUTO_HEALING_POLARITY`.

---

## 3. Dynamic Protocol Recipe Engine

### 3.1 32-Byte Atomic NVS Struct (`HvacRecipeRecord`)
To prevent flash fragmentation and guarantee wear protection, HVAC protocol recipes are packed into a single 32-byte atomic struct fitting into exactly one NVS slot:

```cpp
struct __attribute__((packed)) HvacRecipeRecord {
  uint8_t  magic;                        // 0x52 ('R' for Recipe)
  uint8_t  recipe_ver;                   // Schema version (1)
  uint16_t poll_ms;                      // Polling interval in ms (2 bytes)
  uint32_t baud;                         // Baud rate: 2400, 4800, 9600, etc. (4 bytes)
  uint32_t flags;                        // 32-bit aggregate bitfield (4 bytes)
  char     recipe[MAX_RECIPE_NAME_LEN];  // Recipe name / slug (20 bytes)
};
```

### 3.2 32-Bit Bitfield Mapping
```
Bits 0:     inv_rx     (0 = Normal, 1 = Inverted)
Bits 1:     inv_tx     (0 = Normal, 1 = Inverted)
Bits 2..3:  parity     (0 = None [8N1], 1 = Even [8E1], 2 = Odd [8O1])
Bits 4:     stop_bits  (0 = 1 Stop Bit, 1 = 2 Stop Bits)
Bits 5..31: Reserved   (RS-485 flow control, half-duplex direction)
```

Home Assistant services can trigger dynamic on-the-fly baud rate or recipe changes over the API without recompiling the firmware.

---

## 4. Observability & Diagnostic Pipeline

### 4.1 Dual-Zone Flight Log Buffer (`FlightLogBuffer`)
`FlightLogBuffer` allocates two fixed-size memory zones at compile-time with zero heap overhead:
1. **Zone 1: Frozen Boot Log (`BOOT_LOG_BUFFER_SIZE`)**:
   - Captures all startup diagnostic logs during the boot window.
   - Once the boot window closes, this buffer is permanently frozen and preserved for post-mortem analysis.
2. **Zone 2: Circular Rolling FIFO (`ROLLING_LOG_BUFFER_SIZE`)**:
   - Continuously stores recent log entries and UART frames.
   - Older entries are overwritten once capacity is reached.

### 4.2 Out-of-Band TCP Diagnostic Server (`DiagServer`)
`DiagServer` runs an independent, non-blocking TCP server on port **8888** (`ports::DIAG_SERVER`):
- **Zero Interference**: Runs independently of ESPHome's Native API and Web Server.
- **Non-blocking Backpressure**: Discards bytes safely (`dropped_bytes_`) if a client's network socket is slow, preventing memory exhaustion.
- **10-Second Inactivity Watchdog**: Automatically closes connections if no keystrokes are received for 10 seconds, preventing hung sockets.
- **Immediate Diagnostic On-Connect Snapshot**:
  ```
  1. Boot Banner & Silicon Identity
  2. Flight Log History (Boot & Rolling)
  3. Last 8 HVAC UART Sniffer Frames
  4. Live stream of inbound and outbound HVAC packets
  ```

### 4.3 Diagnostic Tag Filter (`DiagnosticTagFilter`)
Provides high-performance log message interception:
- Deduplicates and sanitizes comma-separated tags defined in brand YAML.
- Anti-recursion defense: strictly ignores tags starting with `openhvac.` to eliminate logging feedback loops.

### 4.4 Native API Request/Response Telemetry & Verdict Dispatcher
When requested by Home Assistant or diagnostic tools, `TelemetryDispatcher` routes queries by subpath (`build`, `bus`, `power`, `identity`, `system`, or `all`), queries `SystemEvaluator` for edge-computed verdicts (`flash_status`, `bus_status`, `power_status`, `identity_status`), and returns direct structured responses via ESPHome Native API `api.respond` with zero event bus overhead.
