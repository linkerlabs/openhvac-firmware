# Hardware Identity, Power & Silicon Lifecycle Architecture

> **In-Depth Technical Guide for Hardware Identity, Power Monitoring, and Silicon Lifecycle**  
> *Subsystems: `HardwareIdentity`, `PowerMonitor`, `SystemLifecycle`, `ProvisioningGuard`, `FactoryCalibration`*

---

## 1. Domain Identity & Bounded Context

This bounded context encompasses the physical hardware truth of the controller:
- **Silicon Identity**: Resolving cryptographic eFuse OTP and factory flash identity against the immutable hardware Rainbow Table.
- **Power Safety**: Analog rail monitoring, brownout detection, and level-shifter supply gating.
- **Silicon Lifecycle**: RTC crash counting, brownout survivability, boot pin hold detection, and 30-second dual-OTA stability qualification.

```mermaid
graph TD
    subgraph Silicon ["Physical Silicon & Memory"]
        EFUSE["eFuse BLK3 (96-bit OTP)"]
        FSEC["Factory Data Sector (0x3FF000)"]
        RTC_RAM["RTC Fast/Slow RAM (s_rtc_store)"]
        ADC_HW["ESP32 ADC1_CH5 (GPIO33)"]
        BOOT_PIN["BOOT Strapping Pin (GPIO0)"]
    end

    subgraph IdentityDomain ["Hardware Identity Subsystem"]
        BREV["BoardResolver"]
        RT["Immutable Rainbow Table (board_variants.h)"]
        HID["HardwareIdentity"]
        PG["ProvisioningGuard"]
    end

    subgraph LifecycleDomain ["Lifecycle & Power Subsystems"]
        PWR["PowerMonitor"]
        LC["SystemLifecycle"]
        CAL["FactoryCalibration"]
    end

    EFUSE --> BREV
    FSEC --> BREV
    BREV --> RT
    RT --> HID
    HID --> PG
    ADC_HW --> PWR
    BOOT_PIN --> PG
    PG --> CAL
    RTC_RAM <--> LC
```

---

## 2. Silicon Identity & Provisioning Verification

### 2.1 The 12-Byte Silicon Identity Structure (`EFUSE_BLK3`)

Commercial OpenHVAC boards have their physical identity burned permanently into **ESP32 eFuse Block 3** (User OTP, 96 bits / 12 bytes):

| Byte Offset | Field Name | Type | Value & Semantics |
| :--- | :--- | :--- | :--- |
| `0..3` | `magic` | `uint32_t` | `0x48564143` ("HVAC" in ASCII) |
| `4` | `pcb_major` | `uint8_t` | Major PCB revision (e.g. `1` for Rev 1.x) |
| `5` | `pcb_minor` | `uint8_t` | Minor PCB revision (e.g. `0` for Rev 1.0, `1` for Rev 1.1) |
| `6` | `hw_variant`| `uint8_t` | BOM assembly variant (`0` = Standard BOM) |
| `7` | `mfg_year` | `uint8_t` | Manufacturing year offset (`26` = 2026) |
| `8` | `mfg_week` | `uint8_t` | Manufacturing ISO calendar week (`1..52`) |
| `9` | `schema_ver` | `uint8_t` | Identity schema version (`1`) |
| `10..11`| `crc16` | `uint16_t` | CRC-16-CCITT across bytes 0..9 (polynomial `0x1021`, init `0xFFFF`) |

### 2.2 Authority Resolution Flow (`BoardResolver::get()`)

When `HardwareIdentity::resolve()` executes, `BoardResolver` resolves authority in a strict priority order:

```mermaid
flowchart TD
    Start([Boot Identity Resolution]) --> ReadEfuse[Read EFUSE_BLK3]
    ReadEfuse --> CheckEfuse{Magic == 'HVAC' &&<br/>CRC16 Valid?}
    
    CheckEfuse -- Yes --> EfuseAuth[Authority = eFuse OTP<br/>Locked Commercial Silicon]
    CheckEfuse -- No --> ReadFlash[Read Sector 0x3FF000<br/>Factory Data C-Struct]
    
    ReadFlash --> CheckFlash{Magic == 'HVAC' &&<br/>CRC16 Valid?}
    CheckFlash -- Yes --> BenchAuth[Authority = Bench Prototype<br/>Using Factory Data Sector]
    CheckFlash -- No --> UnprovAuth[Authority = UNPROVISIONED<br/>Halt Triggered]

    EfuseAuth --> RainbowTable[Query Packed 16-bit ID<br/>in Rainbow Table]
    BenchAuth --> RainbowTable
    UnprovAuth --> SafeHalt[ProvisioningGuard::halt_if_unprovisioned<br/>Infinite 1Hz Safe Blink on GPIO2]

    RainbowTable --> MatchVariant{Variant Found?}
    MatchVariant -- Exact Match --> BindProfile[Bind Matching BoardProfile<br/>e.g. OH-ESP32-R10]
    MatchVariant -- Future Spin --> FutureProfile[Profile Mismatch Flag Set<br/>Bind Latest Known Safe Profile]
```

### 2.3 The Factory Data Sector (`0x3FF000`)
For development boards, bench prototypes, or boards undergoing factory jig calibration, a dedicated 4KB flash sector at `0x3FF000` (`factory_data.h`) stores:
1. `SiliconIdentity` payload.
2. Board Name (`"openhvac"`).
3. Calibration multiplier (`cal_vref` / voltage divider in Q16.16 format).
4. Ed25519 authentication signature (`auth_sig`).

---

## 3. Power Rail Monitoring & Health Diagnostics

### 3.1 Circuit Mechanics (`PowerMonitor`)
On **Rev 1.0** (`OH-ESP32-R10`):
- Monitored Rail: **Internal 3.3V Buck Regulator Rail** (`PowerSenseTarget::BUCK_RAIL_3V3`).
- Divider Circuit: 2× 100kΩ resistors (`divider_ratio: 2.0`) with a 0.1µF filtering capacitor.
- ADC Input Pin: `GPIO33` (ADC1_CH5).
- Voltage Range: Healthy between `3.0V` and `3.6V`.
- Level Shifter: Level-shifter enable pin (`shifter_en_pin`) driven HIGH during `setup()`.

### 3.2 Dual-Point Voltage Sampling Mechanics
1. **Cold Voltage (`v_cold_mv`)**: Sampled immediately in `setup()` before the Wi-Fi radio wakes up and draws high RF current.
2. **Post-RF Voltage (`v_post_rf_mv`)**: Sampled in `SystemLifecycle::loop()` on the exact cycle that Wi-Fi connects.
3. **Maximum RF Voltage Dip (`v_max_dip_mv`)**:
   $$\Delta V_{\text{dip}} = V_{\text{cold}} - V_{\text{post\_rf}}$$
   If $\Delta V_{\text{dip}} > 300\text{ mV}$, the firmware flags an unstable or high-impedance AC power supply.

---

## 4. Silicon Lifecycle & Dual-OTA Rollback Supervisor

### 4.1 Silicon RTC Memory Mechanics
Two dedicated uninitialized RTC memory structures survive software reboots, task watchdogs, and brief voltage brownouts without flash wear:

1. **`SystemLifecycle` Crash Store (`s_rtc_store`)**:
```cpp
OPENHVAC_RTC_ATTR static struct {
  uint32_t magic;                  // 0x48564143 ("HVAC")
  uint32_t brownout_count;         // Incremented on ESP_RST_BROWNOUT
  uint32_t boot_count;             // Lifetime boots since cold power-on
  uint32_t unstable_reboot_count;  // Incremented on boot, cleared after 30s stable runtime + network proof-of-life
  uint32_t prev_uptime_sec;        // Last recorded uptime in seconds before reset
} s_rtc_store;
```

2. **`OtaSlotManager` Rollback & Trial Latch (`s_ota_rtc`)**:
```cpp
OPENHVAC_RTC_ATTR static struct {
  uint32_t magic;                  // 0x4F544153 ("OTAS")
  uint32_t trial_active;           // 1 = Active trial OTA partition pending qualification
  uint32_t fallback_address;       // Physical flash offset of safe previous OTA partition
  uint32_t rollback_count;         // Lifetime hardware rollback incidents (cached from NVS)
  uint32_t pending_alert;          // 1 = Unacknowledged rollback alert pending delivery to Home Assistant
  uint32_t last_fail_reset_code;   // Silicon reset code of failing boot (ESP_RST_PANIC, TASK_WDT, etc.)
} s_ota_rtc;
```

### 4.2 Lifecycle State Machine

```mermaid
stateDiagram-v2
    [*] --> BOOT_INIT : Reset
    BOOT_INIT --> PROVISIONING_CHECK : RTC & Reset Reason Decoded
    PROVISIONING_CHECK --> WIFI_CONNECTING : Provisioning Verified
    PROVISIONING_CHECK --> ROLLBACK_TRIGGERED : Crash Loop Detected (unstable_reboot >= 2)
    WIFI_CONNECTING --> HVAC_DISCOVERY : Wi-Fi Connected & RF Dip Measured
    HVAC_DISCOVERY --> TRIAL_QUALIFYING : AC Bus Detected (if ota_state.is_trial)
    
    state TRIAL_QUALIFYING {
        [*] --> Evaluating
        Evaluating --> ExtendedProbation : Uptime >= 30s && Wi-Fi Disconnected (Router rebooting)
        Evaluating --> FastTrackStable : Uptime >= 30s && Wi-Fi Connected
        ExtendedProbation --> FastTrackStable : Wi-Fi Links Later (Anytime)
    }

    FastTrackStable --> COMMITTED_STABLE : commit_stable_slot() sealed in otadata
    TRIAL_QUALIFYING --> ROLLBACK_TRIGGERED : CPU Panic / Watchdog Bite during probation
    TRIAL_QUALIFYING --> DEGRADED_OPERATION : Hardware Fault / Profile Mismatch
    DEGRADED_OPERATION --> COMMITTED_STABLE : Fault Cleared
```

### 4.3 Decoupled Network Stability & Silicon Rollback Rules
When a new firmware image is flashed via ESPHome OTA Protocol v2 (Port 3232) or manual slot swap:
1. **Probation Tracking**: The image boots with `ota_state.is_trial = true` and `unstable_reboot_count` starts at `1`.
2. **Silicon Crash Protection**:
   - If a real crash, panic, or watchdog bite occurs before 30 seconds:
     - `unstable_reboot_count` increments to `2`.
     - The reset reason (`ESP_RST_PANIC`, `ESP_RST_TASK_WDT`, `ESP_RST_BROWNOUT`) is captured into `s_ota_rtc.last_fail_reset_code`.
     - On the 2nd unstable boot, `SystemLifecycle::init()` detects the crash loop.
     - `esp_ota_mark_app_invalid_rollback_and_reboot()` permanently condemns the partition in `otadata` and boots back into the safe slot `ota_0`.
     - Upon booting `ota_0`, `detect_and_acknowledge_rollback()` reads `last_fail_reset_code`, persists it to NVS (`last_fail_code`), maps it to a canonical string (`panic_crash`, `task_watchdog`, `interrupt_watchdog`, `supply_brownout`), and fires `openhvac_event: ota_rollback` with that exact reason to Home Assistant.
3. **Decoupled Network Stability (No False Rollbacks on Router Outages)**:
   - If $t \ge 30\text{ seconds}$ elapses without hardware faults **and** Wi-Fi is connected:
     - `SystemLifecycle::poll_runtime()` calls `OtaSlotManager::commit_stable_slot()`.
     - `esp_ota_mark_app_valid_cancel_rollback()` permanently seals the slot in `otadata`.
     - `unstable_reboot_count` is reset to `0`, `trial_active` is cleared, and `flash_stability_sealed` is emitted.
   - If $t \ge 30\text{ seconds}$ elapses but Wi-Fi is **not** connected (e.g. router rebooting, bench-testing):
     - The controller **does NOT roll back**.
     - It remains in `TRIAL_QUALIFYING` extended probation.
     - The moment Wi-Fi associates (minutes later when the router finishes booting), stability is sealed on the spot.
     - If the network never appears, ESPHome's fallback Captive Portal AP (`OpenHVAC Setup`) activates at 60 seconds without destroying the firmware update.

### 4.4 BOOT Pin Recovery Window & Self-Calibration
During early boot (the first 500ms), `ProvisioningGuard::evaluate_boot_window()` inspects `GPIO0` (BOOT pin):
- **Hold for $\ge 300\text{ms}$**: Enters `RadioMode::NO_RADIO_CAL` (Wi-Fi radio inhibited). Rapidly blinks `GPIO2` status LED and executes autonomous ADC factory self-calibration against the hardware reference.
- **3+ Consecutive Unstable Boots**: Forces `RadioMode::RECOVERY_OVERRIDE` (Wi-Fi forced ON, ignoring button hold) to guarantee remote recovery over AP / captive portal.
