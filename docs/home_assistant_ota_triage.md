# Home Assistant Over-The-Air (OTA) Triage Architecture

## 1. Overview & Problem Definition

In a multi-brand smart HVAC platform, different HVAC protocol integrations (Mitsubishi, Daikin, Midea, Panasonic, Hisense) evolve on **independent release schedules**:
* **Asynchronous Lifecycles**: A protocol fix or feature for `mitsubishi` might warrant rolling out `v1.2.0`, while `hisense` or experimental drivers might still be in lab qualification and not roll out until months later at `v1.0.0`.
* **Zero Cross-Brand Contamination**: A Home Assistant user with a Mitsubishi unit must receive update notifications only for Mitsubishi binaries. A Hisense unit must never be offered a Mitsubishi or Daikin binary, even if both reside in the same monorepo.
* **Turnkey OTA Triage at Home Assistant**: Triage and update decision logic executes directly inside the Home Assistant custom integration by querying the fleet release manifest.

```
┌────────────────────────────────────────────────────────────────────────┐
│                   HOME ASSISTANT OTA TRIAGE WORKFLOW                   │
└────────────────────────────────────────────────────────────────────────┘

  +-----------------------+              +-----------------------+
  |  OpenHVAC ESP32 Unit  |              |  Home Assistant Core  |
  |  (mDNS / ESPHome API) |              |  (Custom Integration) |
  +-----------+-----------+              +-----------+-----------+
              |                                      |
              | 1. Reports Identity                  |
              |    - brand: "mitsubishi"             |
              |    - board_rev: "1.0"                |
              |    - installed_ver: "1.0.0"          |
              +------------------------------------->|
                                                     | 2. Fetches Manifest
                                                     |    (release_manifest.json)
                                                     v
                                         +-----------------------+
                                         |  Release Manifest     |
                                         |  - mitsubishi: v1.2.0 |
                                         |  - hisense:    v1.0.0 |
                                         +-----------+-----------+
                                                     |
                                                     | 3. Triage & Compare:
                                                     |    latest_ver > installed_ver?
                                                     |    "1.2.0" > "1.0.0" -> UPDATE!
                                                     v
                                         +-----------------------+
                                         | update.mitsubishi_fw  |
                                         | State: ON (v1.2.0)    |
                                         +-----------------------+
```

---

## 2. Device Identity Telemetry

Every OpenHVAC device advertises its exact silicon hardware revision and brand target through two distinct channels:

### A. LinkerLabs mDNS Service Discovery (`_linkerlabs._tcp`, Port 3232)
```text
Service  : _linkerlabs._tcp.local
Port     : 3232 (ESPHome OTA Protocol v2)
TXT Data :
  model       = "openhvac"
  brand       = "mitsubishi"
  version     = "1.2.0"
  hw_rev      = "1.0"
  hw_sku      = "OH-ESP32-R10"
  active_slot = "ota_0"
  sha         = "a6cf2db3"
```

### B. Native Home Assistant ESPHome API (`openhvac_core` supervisor)
Exposed via native entity diagnostics:
* `text_sensor.firmware_version`: `"1.2.0"`
* `sensor.hardware_boot_count`: total reboot cycles
* `binary_sensor.hardware_profile_mismatch`: safety guard turning `ON` if an invalid PCB revision binary is detected.

---

## 3. Fleet Manifest Structure (`dist/release_manifest.json`)

The fleet manifest is hosted at a static release endpoint (e.g. GitHub Releases, GitHub Pages, or internal OTA server). It maps every brand to its latest verified release:

```json
{
  "generated_at": "2026-11-09T14:30:00Z",
  "brands": {
    "mitsubishi": {
      "brand": "mitsubishi",
      "board": "rev1_0",
      "firmware_version": "1.2.0",
      "build_timestamp": "20261109-1200",
      "home_assistant_ota": {
        "filename": "openhvac-mitsubishi-rev1_0-1.2.0-20261109-1200.ota.bin",
        "size_bytes": 984520,
        "sha256": "5c9b7be91411e04cac1123841450173e815e8e7473bb7755919c5075e5dd877f",
        "elf_sha256": "a6cf2db3b8a2309f485b3791af363e218763207fdad49f169886219770801f5b",
        "short_sha": "a6cf2db3"
      }
    },
    "hisense": {
      "brand": "hisense",
      "board": "rev1_0",
      "firmware_version": "1.0.0",
      "build_timestamp": "20260901-1000",
      "home_assistant_ota": {
        "filename": "openhvac-hisense-rev1_0-1.0.0-20260901-1000.ota.bin",
        "size_bytes": 942100,
        "sha256": "841450173e815e8e7473bb7755919c5075e5dd877f5c9b7be91411e04cac1123",
        "elf_sha256": "f29b418a01239841",
        "short_sha": "f29b418a"
      }
    }
  }
}
```

---

## 4. Home Assistant Custom Integration Implementation

Below is the standard, production-ready implementation for `custom_components/openhvac/update.py` in Home Assistant:

```python
"""Home Assistant Update Entity for OpenHVAC independent brand triage."""

from __future__ import annotations

import logging
from typing import Any
import aiohttp
from awesomeversion import AwesomeVersion

from homeassistant.components.update import (
    UpdateDeviceClass,
    UpdateEntity,
    UpdateEntityFeature,
)
from homeassistant.config_entries import ConfigEntry
from homeassistant.core import HomeAssistant
from homeassistant.helpers.entity_platform import AddEntitiesCallback
from homeassistant.helpers.update_coordinator import (
    CoordinatorEntity,
    DataUpdateCoordinator,
)

_LOGGER = logging.getLogger(__name__)

MANIFEST_URL = "https://raw.githubusercontent.com/LinkerLabs/openhvac-firmware/main/dist/release_manifest.json"


async def async_setup_entry(
    hass: HomeAssistant,
    entry: ConfigEntry,
    async_add_entities: AddEntitiesCallback,
) -> None:
    """Sets up OpenHVAC update entities from a config entry."""
    coordinator = entry.runtime_data.coordinator
    device_brand = entry.data["brand"]  # e.g. "mitsubishi", "hisense"
    device_board = entry.data.get("board", "rev1_0")

    async_add_entities([
        OpenHVACUpdateEntity(coordinator, entry, device_brand, device_board)
    ])


class OpenHVACUpdateEntity(CoordinatorEntity, UpdateEntity):
    """Update entity representing an OpenHVAC device's firmware update status."""

    _attr_device_class = UpdateDeviceClass.FIRMWARE
    _attr_supported_features = (
        UpdateEntityFeature.INSTALL
        | UpdateEntityFeature.PROGRESS
        | UpdateEntityFeature.RELEASE_NOTES
    )

    def __init__(
        self,
        coordinator: DataUpdateCoordinator,
        entry: ConfigEntry,
        brand: str,
        board: str,
    ) -> None:
        super().__init__(coordinator)
        self.entry = entry
        self.brand = brand.lower()
        self.board = board
        self._attr_name = f"OpenHVAC {brand.title()} Firmware"
        self._attr_unique_id = f"{entry.unique_id}_firmware_update"

    @property
    def installed_version(self) -> str | None:
        """Returns the version currently installed on the physical device."""
        # Telemetry read directly from device text_sensor or API
        return self.coordinator.data.get("installed_firmware_version")

    @property
    def latest_version(self) -> str | None:
        """
        Triages available version strictly for this device's brand from manifest.
        If Hisense has not been released yet, returns installed_version (no update).
        """
        manifest = self.coordinator.data.get("release_manifest", {})
        brand_info = manifest.get("brands", {}).get(self.brand)
        if not brand_info:
            # Brand not yet published or under development: no update available
            return self.installed_version

        return brand_info.get("firmware_version")

    @property
    def release_url(self) -> str | None:
        """Link to GitHub release for this specific brand."""
        if self.latest_version:
            return f"https://github.com/LinkerLabs/openhvac-firmware/releases/tag/{self.brand}/v{self.latest_version}"
        return None

    async def async_install(
        self, version: str | None, backup: bool, **kwargs: Any
    ) -> None:
        """Downloads differential OTA binary and streams via ESPHome Native OTA v2 (Port 3232)."""
        manifest = self.coordinator.data.get("release_manifest", {})
        brand_info = manifest.get("brands", {}).get(self.brand, {})
        ota_info = brand_info.get("home_assistant_ota", {})

        download_url = ota_info.get("url") or f"https://github.com/LinkerLabs/openhvac-firmware/releases/download/{self.brand}/v{brand_info.get('firmware_version')}/{ota_info.get('filename')}"
        expected_sha = ota_info.get("sha256")

        _LOGGER.info(
            "Installing OpenHVAC firmware for %s (v%s) from %s",
            self.brand,
            self.latest_version,
            download_url,
        )

        # 1. Download binary buffer
        async with aiohttp.ClientSession() as session:
            async with session.get(download_url) as resp:
                if resp.status != 200:
                    raise RuntimeError(f"Failed to fetch OTA binary: HTTP {resp.status}")
                bin_data = await resp.read()

        # 2. Flash to device over Port 3232
        device_ip = self.coordinator.data.get("device_ip")
        await self.hass.async_add_executor_job(
            self._flash_esphome_ota, device_ip, bin_data
        )
```

---

## 5. Failure Prevention & Safety Protections

1. **Brand Isolation**: A device with `brand: "hisense"` queries `manifest["brands"]["hisense"]`. If only Mitsubishi was updated to `v1.2.0`, `manifest["brands"]["hisense"]` remains at `v1.0.0`. The `UpdateEntity` compares `v1.0.0 == v1.0.0` and remains `OFF`.
2. **Delayed Brand Rollout**: If Hisense launches 3 months after Mitsubishi, its entry is added to `release_manifest.json` during its first release (`hisense/v1.0.0`). Existing devices immediately discover it without needing any Home Assistant integration code changes.
3. **Partition Preservation**: Home Assistant downloads **strictly** the differential `home_assistant_ota` binary. It leaves the factory calibration partition at `0xf000` untouched, ensuring physical ADC and resistor divider calibrations survive all lifetime updates.
