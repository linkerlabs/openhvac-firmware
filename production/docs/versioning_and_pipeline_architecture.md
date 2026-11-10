# OpenHVAC Versioning, Hardware Identity & Pipeline Architecture

This document provides a comprehensive, end-to-end architectural guide to how OpenHVAC handles **Firmware Application Versioning**, **Multi-Revision PCB Hardware Profiles**, and the **Developer Experience** across daily coding, pre-flight verification, automated releases, and factory jig provisioning.

---

## 1. Architectural Philosophy: Separating the Two Lifecycles

In commercial IoT and smart HVAC controllers, conflating software releases with physical hardware revisions is the #1 source of build system fragility. OpenHVAC strictly decouples these two independent lifecycles:

```
┌────────────────────────────────────────────────────────────────────────┐
│                        TWO INDEPENDENT LIFECYCLES                      │
└────────────────────────────────────────────────────────────────────────┘

  FIRMWARE APPLICATION LIFECYCLE (Software)
  • Follows Semantic Versioning: MAJOR.MINOR.PATCH (e.g. 1.0.0, 1.0.1, 1.1.0)
  • Updates frequently via Over-The-Air (OTA) updates.
  • Single source of truth: Git Tags (v1.0.0) with root ./VERSION fallback.
  • One firmware release runs across multiple PCB revisions.

  HARDWARE PCB REVISION LIFECYCLE (Physical Silicon)
  • Follows Hardware Spins: MAJOR.MINOR (e.g. Rev 1.0, Rev 1.1, Rev 2.0)
  • Burned once at the factory into ESP32 eFuse & Factory NVS partition (0xf000).
  • Hardware PCBs do NOT have "patch" versions (circuits don't have patch 1.0.4).
  • Stored on silicon as a clean 2-byte integer (u8 major, u8 minor).
```

---

## 2. Firmware Versioning: Independent Brand Lifecycles in a Monorepo

### The Multi-Target Real-World Problem
In multi-brand HVAC firmware ecosystems, assuming a single unified version across all binaries is fundamentally flawed:
* **Asynchronous Release Cycles**: A protocol fix or feature for `mitsubishi` might warrant rolling out `v1.2.0`, while `hisense` or experimental drivers might still be in lab qualification and not roll out until months later at `v1.0.0`.
* **Home Assistant OTA Triage**: Home Assistant update entities inspect device metadata (`brand`, `installed_version`). If all targets share a single global version, updating Mitsubishi falsely triggers or blocks updates for other brands.
* **Why Independent Repos Were Rejected**: Splitting into separate brand repositories destroys architectural cohesion:
  - Duplicated hardware pinout definitions and board profiles (`yaml/board/rev1_0.yaml`).
  - Desynchronized platform C++ services (`components/openhvac_core`, `components/captive_portal`).
  - Loss of unified Docker compiler caching (`openhvac_cache` volume).
  - High maintenance overhead and fragmented bug fixes.

OpenHVAC solves this through **Brand-Scoped Versioning** inside a clean, high-performance monorepo:

```
┌────────────────────────────────────────────────────────────────────────┐
│             OPENHVAC INDEPENDENT BRAND VERSION RESOLUTION              │
└────────────────────────────────────────────────────────────────────────┘

  1. BRAND-SCOPED GIT TAG (Highest Priority)
     • Tag format: <brand>/v<MAJOR>.<MINOR>.<PATCH> (e.g. mitsubishi/v1.2.0)
     • Allows cutting independent releases for individual brands without
       affecting other brand release histories.

  2. GLOBAL FLEET GIT TAG (Fleet-wide Release)
     • Tag format: v<MAJOR>.<MINOR>.<PATCH> (e.g. v1.0.0)
     • Used when rolling out coordinated updates across all production brands.

  3. BRAND YAML DECLARATION (Offline & Local Development)
     • In yaml/brands/<brand>.yaml: brand_version: "1.0.0"
     • Guarantees explicit self-describing versions even when building from a
       raw source tarball or offline container without Git metadata.

  4. ROOT ./VERSION (Monorepo Baseline Fallback)
     • Simple 1-line fallback text file (1.0.0).
```

### Manifest Merging & Home Assistant OTA Triage
When cutting a release for a single brand (`python build.py --brand mitsubishi --release minor`):
1. The toolchain compiles and validates only the targeted brand.
2. The brand-isolated manifest is written to `dist/<brand>/manifest.json`.
3. The global `dist/release_manifest.json` is updated **non-destructively**: it merges the newly released brand's manifest while preserving all other previously released brands (e.g. Hisense `1.0.0`, Daikin `1.1.0`).
4. Home Assistant fetches `release_manifest.json`, looks up the device's specific `brand`, and accurately presents update entities without cross-brand contamination.

### Cache Protection: Why Git Strings Never Touch YAML
ESPHome calculates a SHA-256 hash of the entire YAML configuration Abstract Syntax Tree (AST) before building. If a Python script injects dynamic Git hashes or timestamps into YAML substitutions:
* **The Trap**: Every commit, comment edit, or branch change alters the YAML hash. ESPHome marks the entire configuration as dirty, throwing away the CMake/Ninja cache and forcing a full **2.5-minute clean recompilation** of all 90+ framework files (FreeRTOS, mbedtls, Arduino core, lwip, Wi-Fi drivers).
* **The OpenHVAC Rule**: Composed YAML files use the stable release SemVer (`1.0.0`). Dynamic build metadata (exact commit hash, dirty status, compile timestamp) is extracted at compile time using C++ preprocessor macros (`__DATE__ " " __TIME__` and `-D` compiler flags). Ninja detects that only `openhvac_core.cpp` needs recompiling.
* **The Result**: Incremental rebuilds during development take **under 3 seconds**.

---

## 3. Multi-Revision PCB Hardware Architecture

As OpenHVAC matures, physical circuit boards evolve through different hardware revisions:
* **Rev 1.0**: Initial mass-production PCB (ESP32-WROOM-32UE, normal-biased UART2 level shifter, 100kΩ ADC divider).
* **Rev 1.1**: Minor PCB spin (e.g., optimized trace routing, updated filtering capacitor, or adjusted resistor divider values).
* **Rev 2.0**: Major hardware redesign (e.g., migration to ESP32-S3 or isolated RS485 transceiver).

### Declaring a Board Profile (`yaml/board/<board>.yaml`)
Each physical PCB revision has its own isolated profile file (e.g. `yaml/board/rev1_0.yaml`). It defines both the physical pinout and the factory hardware identity:

```yaml
# ==============================================================================
# OpenHVAC Hardware Board Profile: Rev 1.0
# Target MCU: ESP32-WROOM-32UE (4MB Flash, External U.FL Antenna)
# ==============================================================================

openhvac_nvs:
  board_name: "openhvac"       # Product family code
  board_rev: "1.0"             # Strictly MAJOR.MINOR hardware spin
  cal_vref: 1100               # Factory calibrated ADC Vref (mV)
  cal_divider: 2000            # Resistor divider ratio * 1000 (2.000x fixed-point)
  mfg_batch: "2026-B1"         # Manufacturing production lot
  schema_version: 1            # NVS partition schema version

substitutions:
  hvac_rx_pin: "GPIO16"
  hvac_tx_pin: "GPIO17"
  status_led_pin: "GPIO2"
  buck_adc_pin: "GPIO33"
  diag_tx_pin: "GPIO1"
  diag_rx_pin: "GPIO3"

esp32:
  board: esp32dev
  framework:
    type: arduino
  partitions: ../../yaml/board/partitions.csv
```

### Python Deconstruction & Strict Validation
The Python toolchain (`toolchain/config.py::load_board_profile`) strictly validates `board_rev` using regex `^(\d+)\.(\d+)$`:
* If someone enters `1.0.0` or `rev1`, the toolchain fails fast with an immediate error:
  ```
  ValueError: Invalid board revision format in 'rev1_0.yaml': '1.0.0'. 
  Hardware revisions must follow strictly 'MAJOR.MINOR' (e.g. '1.0', '1.1'). 
  PCBs do not have patch versions.
  ```
* The toolchain deconstructs `"1.0"` into two 1-byte integers:
  $$\text{board\_rev\_major} = 1 \quad (\text{u8})$$
  $$\text{board\_rev\_minor} = 0 \quad (\text{u8})$$

### The 2-Byte Silicon Representation (NVS & eFuse)
User eFuses on the ESP32 (`EFUSE_BLK3` / `USER_DATA`) are limited to **256 bits (32 bytes)** total. Burning ASCII strings like `"1.0.0"` is wasteful and fragile.

OpenHVAC represents hardware revision in factory NVS and eFuses using a clean 2-byte structure:
* `board_rev_major`: `u8` (1 byte)
* `board_rev_minor`: `u8` (1 byte)
* Packed 16-bit register: `(major << 8) | minor` $\rightarrow$ `0x0100` for Rev 1.0, `0x0101` for Rev 1.1.

The factory NVS binary generator (`python build.py --nvs`) translates `rev1_0.yaml` into an Espressif NVS binary with strictly **7 canonical keys**:

| NVS Key | Type | Size | Example | Description |
| :--- | :--- | :--- | :--- | :--- |
| `board_name` | `string` | 8 bytes | `"openhvac"` | Device model name |
| `board_rev_major` | `u8` | 1 byte | `1` | Hardware major revision |
| `board_rev_minor` | `u8` | 1 byte | `0` | Hardware minor revision |
| `cal_vref` | `u16` | 2 bytes | `1100` | Measured bandgap Vref (mV) |
| `cal_divider` | `u16` | 2 bytes | `2000` | Fixed-point divider ratio ($2000 / 1000.0 = 2.000\times$) |
| `mfg_batch` | `string` | 7 bytes | `"2026-B1"` | Factory production lot |
| `schema_version` | `u8` | 1 byte | `1` | Calibration schema format |

---

## 4. Hardware Safety Watchdog & Profile Mismatch Detection

When OpenHVAC boots, `openhvac_core.cpp` loads the physical identity from the dedicated `factory_cal` partition (`0xf000`):
1. **Reads Identity**: Reads `board_rev_major` and `board_rev_minor` via `nvs_get_u8`.
2. **Applies Calibration**: Reads `cal_divider` (2000) and divides by `1000.0f` to yield `2.0f`. The 3.3V buck rail ADC sensor uses a dynamic lambda filter:
   ```yaml
   filters:
     - lambda: 'return x * id(core_system)->get_cal_divider();'
   ```
   Physical resistor tolerances measured by the factory jig directly correct live telemetry in Home Assistant!
3. **Firmware Mismatch Gate**: If an OTA firmware binary compiled for `Rev 2.0` is accidentally flashed onto a `Rev 1.0` PCB, the supervisor detects that compiled revision does not match silicon revision:
   ```text
   [E][openhvac.core:120]: CRITICAL: Firmware target (openhvac Rev 2.0) does NOT match physical board (openhvac Rev 1.0)!
   ```
   A persistent Home Assistant binary sensor (`OpenHVAC Hardware Profile Mismatch`) turns `ON` to alert the user immediately.

---

## 5. Developer Guide: Daily Dev, Testing, and Releases

### Unified CLI Runner (`build.py`)
All interactions use `build.py` (zero external Python dependencies, 100% standard library):

```bash
# List all discovered boards and HVAC brand integrations
python build.py --list
```

---

### Daily Development Loop (Speed & Fast Feedback)

#### 1. Instant Syntax & Composition Validation (Pre-Flight Gate)
Before compiling full binaries, validate that YAML syntax, component registrations, and substitutions are 100% valid across all brands:
```bash
# Validate single brand (~2.1 seconds)
python build.py --brand daikin -a config

# Validate ALL 5 production brands in batch (~10.8 seconds total!)
python build.py --brand all -a config
```

#### 2. Compiling a Target Brand
Compile a binary for the default board (`rev1_0`):
```bash
python build.py --brand daikin
```
Because of Docker caching (`openhvac_cache` volume) and ccache acceleration:
* First cold build: ~2m 30s.
* Incremental rebuild after editing C++ code or driver logic: **~2.5 seconds**.

#### 3. Targeting a Specific Hardware Revision
When testing a new board spin (e.g. `rev1_1`):
```bash
python build.py --brand mitsubishi --board rev1_1
```

#### 4. Generating the Factory NVS Partition Binary
To generate the 16 KB isolated calibration binary for factory jig flashing:
```bash
python build.py --nvs
# Generates: dist/openhvac-rev1_0.factory_nvs.bin (16,384 bytes @ offset 0xf000)
```

#### 5. Inspecting Embedded Binary Headers
Verify that the ESP-IDF application descriptor (`esp_app_desc_t`) contains the exact metadata expected by factory jigs:
```bash
python build.py --inspect dist/daikin/openhvac-daikin-rev1_0-1.0.0-*.factory.bin
```
Output:
```text
=================================================================
ESP32 Embedded Binary Descriptor (openhvac-daikin-rev1_0-1.0.0-20261107-1852.factory.bin)
=================================================================
  Brand Target     : daikin
  Firmware Version : 1.0.0
  Board Revision   : 1.0
  Git Tracking     : 1230942-dirty
  ESPHome Core     : 2026.10.2
  ESP-IDF Core     : v5.5.6
  ELF SHA-256      : a6cf2db3b8a2309f485b3791af363e218763207fdad49f169886219770801f5b
  Header Offset    : 0x20020
=================================================================
```

---

### Cutting an Official Release (`build.py --release`)

The release workflow is 100% automated, atomic, and gated by compiler verification.

#### Step 1: Simulate the Release (Dry Run)
Verify everything without creating Git commits or tags:
```bash
python build.py --release patch --dry-run
```
What the runner does during a dry run:
1. Gathers unreleased Git commit messages since the previous tag to build a preview changelog.
2. Checks working directory cleanliness (refuses to run if uncommitted code is present).
3. Computes new SemVer: `1.0.0` $\rightarrow$ `1.0.1`.
4. Compiles all brands to guarantee 100% clean compilation.
5. Verifies all generated binaries with the binary inspector.
6. Reverts any test state without pushing tags.

#### Step 2: Execute Official Release
When ready to release:
```bash
python build.py --release patch
# or for minor/major releases:
python build.py --release minor
python build.py --release major
```
What happens automatically:
1. **SemVer Bump**: Computes new version (`v1.0.1`).
2. **Offline Fallback Sync**: Updates `./VERSION` to `1.0.1`.
3. **Pre-flight Gate**: Compiles all production brands (`daikin`, `hisense`, `midea`, `mitsubishi`, `panasonic`).
4. **Binary Integrity Check**: Inspects every binary's embedded descriptor.
5. **Git Tagging**: Tags `git tag -a v1.0.1 -m "Release v1.0.1"`.
6. **Manifest Generation**: Generates `dist/<brand>/manifest.json` and `dist/release_manifest.json` with SHA-256 checksums and segregated jig provisioning layouts.
7. **Zero Commit Noise**: Zero synthetic "bump version" commits in Git history.

---

## 6. Factory Jig Provisioning vs. Home Assistant OTA

OpenHVAC strictly segregates the factory flashing layout from consumer OTA updates in `dist/<brand>/manifest.json`:

```json
{
  "brand": "daikin",
  "board": "rev1_0",
  "firmware_version": "1.0.0",
  "jig_provisioning": {
    "flash_layout": [
      {
        "name": "factory_firmware",
        "filename": "openhvac-daikin-rev1_0-1.0.0-20261107-1458.factory.bin",
        "flash_offset": "0x0",
        "size_bytes": 1052080,
        "sha256": "0173e815e8e7473bb7755919c5075e5dd877f5c9b7be91411e04cac112384145"
      },
      {
        "name": "hardware_nvs",
        "filename": "openhvac-rev1_0.factory_nvs.bin",
        "flash_offset": "0xf000",
        "partition_name": "factory_cal",
        "size_bytes": 16384,
        "sha256": "5658e04b2b5f55a6282884c55a88bf9ae1b33df42bce50befc567b08817f0b53"
      }
    ]
  },
  "home_assistant_ota": {
    "filename": "openhvac-daikin-rev1_0-1.0.0-20261107-1458.ota.bin",
    "size_bytes": 921008,
    "sha256": "ac6d1cd85a973419c98b171294a510e63cc60b0469b6f62c4b61b05372ba1316"
  }
}
```

* **The Factory Jig** reads `jig_provisioning.flash_layout`: flashes the complete factory image (bootloader + partition table + app) at `0x0`, and burns the board's calibrated hardware NVS image directly to offset `0xf000`.
* **Home Assistant** reads `home_assistant_ota`: downloads strictly the differential application OTA binary, updating application firmware while leaving the factory calibration partition at `0xf000` completely untouched across lifetime OTA updates.
