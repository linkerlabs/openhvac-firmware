# Adding a New HVAC Brand Protocol

OpenHVAC is architected to make adding new HVAC brands straightforward. Each brand is completely decoupled from hardware pinouts and core IoT infrastructure.

---

## The Complete End-to-End Workflow

### Step 1: Initial Lab / Experimental Staging
When developing and qualifying a new HVAC driver on the bench (e.g. Fujitsu, Toshiba, LG), create the profile under `yaml/experimental/<brand>.yaml`. This ensures the new brand is discoverable by developers without being compiled into production batch releases (Daikin, Midea, Panasonic and the RS-485 Hisense variant currently live there):

```yaml
# yaml/experimental/fujitsu.yaml

substitutions:
  hvac_brand_name: "Fujitsu General"
  hvac_protocol_port: "UART"
  hvac_integration: "username/esphome-fujitsu-ac"
  hvac_lib_version: "v1.0.0"
  brand_version: "1.0.0"      # Starting initial SemVer for this brand

external_components:
  - source:
      type: git
      url: https://github.com/username/esphome-fujitsu-ac
      ref: <commit hash>  # v1.0.0   (a tag can move; `git ls-remote <url> v1.0.0` gives the hash)
    components: [ fujitsu_ac ]

uart:
  id: hvac_uart
  tx_pin: ${hvac_tx_pin}
  rx_pin: ${hvac_rx_pin}
  baud_rate: 9600
  parity: EVEN

climate:
  - platform: fujitsu_ac
    id: hvac_unit
    name: "${friendly_name}"
    visual:
      min_temperature: 16 °C
      max_temperature: 30 °C
      temperature_step: 0.5 °C
```

### Step 2: Validate Syntax and Composition
Run fast syntax and AST validation (~2.5s) without full compilation:
```bash
python build.py --brand fujitsu -a config
```

### Step 3: Test Hardware Bench Build
Compile test firmware for the hardware board:
```bash
python build.py --brand fujitsu
```
The output binaries will be placed in `diy/fujitsu/openhvac-fujitsu-<version>.factory.bin`.

### Step 4: Promote to Production
Once bench qualification and protocol sniffing tests pass, move the file to production:
```bash
mv yaml/experimental/fujitsu.yaml yaml/brands/fujitsu.yaml
```
Verify discovery:
```bash
python build.py --list
# Outputs: - fujitsu  [v1.0.0] [v1.0.0] username/esphome-fujitsu-ac
```

### Step 5: Cut the Initial Independent Release (`fujitsu/v1.0.0`)
Cut the initial release for this brand without touching or recompiling other brands:
```bash
# 1. Simulate release with dry run:
python build.py --brand fujitsu --release 1.0.0 --dry-run

# 2. Execute release:
python build.py --brand fujitsu --release 1.0.0
```

What happens automatically:
1. **Target Isolation**: Only `fujitsu` is compiled and verified.
2. **Git Tagging**: Creates annotated tag `fujitsu/v1.0.0`.
3. **Non-Destructive Manifest Insertion**: `fujitsu` is added to `channels.json`:
   ```json
   {
     "brands": {
       "mitsubishi": { "firmware_version": "1.3.0", ... },
       "hisense":    { "firmware_version": "1.1.0", ... },
       "fujitsu":    { "firmware_version": "1.0.0", ... }
     }
   }
   ```
4. **Home Assistant Triage**: As soon as a Fujitsu unit boots, Home Assistant reads `brand: "fujitsu"`, compares with `manifest["brands"]["fujitsu"]`, and manages OTA updates seamlessly.

