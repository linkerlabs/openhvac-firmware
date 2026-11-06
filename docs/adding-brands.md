# Adding a New HVAC Brand Protocol

OpenHVAC is architected to make adding new HVAC brands straightforward. You only need to define a single YAML snippet containing the UART baud rate and the brand's ESPHome climate component.

---

## Step-by-Step Guide

### 1. Create Brand Definition
Create a new file in `yaml/brands/<brand_name>.yaml`.

For example, to add a Fujitsu or Toshiba protocol:

```yaml
# yaml/brands/fujitsu.yaml

external_components:
  - source: github://username/esphome-fujitsu-ac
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

### 2. Follow Required Conventions
* **UART Pin Variables**: Always reference `${hvac_tx_pin}` and `${hvac_rx_pin}`. Do not hardcode GPIO numbers, as these are provided dynamically by the active board profile (`yaml/board/*.yaml`).
* **Entity Naming**: Use `${friendly_name}` for the primary climate entity name, ensuring proper branding and Home Assistant entity ID generation.
* **UART Bus ID**: Use `id: hvac_uart` for the UART interface connected to the HVAC unit.

### 3. Verify Configuration Syntax
Use `build.py` to test composition and ESPHome config validation without waiting for full compilation:

```bash
python build.py --brand fujitsu -a config
```

### 4. Test Compilation
Compile the binary in the Docker container:

```bash
python build.py --brand fujitsu
```

The output will be placed in `dist/fujitsu/` with both `.factory.bin` and `.ota.bin` images, complete with SHA-256 checksums and a `manifest.json`.
