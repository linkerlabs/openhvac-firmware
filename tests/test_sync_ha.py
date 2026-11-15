import json
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

_THIS_DIR = Path(__file__).resolve().parent
_PROD = _THIS_DIR.parent if (_THIS_DIR.parent / "toolchain").exists() else _THIS_DIR.parent / "production"
if _PROD.exists() and str(_PROD) not in sys.path:
    sys.path.insert(0, str(_PROD))

from toolchain.config import (
    CHANNELS_MANIFEST_FILENAME,
    HA_CUSTOM_COMPONENTS_DIR,
    HA_DIR_ENV_VAR,
    HA_INTEGRATION_DOMAIN,
    HA_RELEASES_DIR,
)
from production.ops.sync_ha import (
    find_ha_integration_dir,
    sync_artifacts_to_ha,
)


class TestSyncHA(unittest.TestCase):
    def test_find_ha_integration_dir_env(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            ha_path = Path(tmpdir)
            comp_path = ha_path / HA_CUSTOM_COMPONENTS_DIR / HA_INTEGRATION_DOMAIN
            comp_path.mkdir(parents=True)
            with patch.dict(os.environ, {HA_DIR_ENV_VAR: str(ha_path)}):
                res = find_ha_integration_dir()
                self.assertEqual(res, comp_path)

    def test_sync_artifacts_to_ha_mock(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            root = Path(tmpdir)
            ha_comp = root / "ha-openhvac" / HA_CUSTOM_COMPONENTS_DIR / HA_INTEGRATION_DOMAIN
            ha_comp.mkdir(parents=True)

            dist_dir = root / "dist"
            dist_dir.mkdir(parents=True)
            brand_dir = dist_dir / "mitsubishi"
            brand_dir.mkdir(parents=True)
            ota_file = brand_dir / "openhvac-mitsubishi-rev1_0-1.0.0.ota.bin"
            ota_file.write_bytes(b"dummy_ota_payload")

            brand_manifest = {
                "brand": "mitsubishi",
                "home_assistant_ota": {
                    "filename": "openhvac-mitsubishi-rev1_0-1.0.0.ota.bin",
                    "sha256": "abc123",
                },
            }
            (brand_dir / "manifest.json").write_text(json.dumps(brand_manifest), encoding="utf-8")
            channels_file = dist_dir / CHANNELS_MANIFEST_FILENAME
            channels_file.write_text('{"schema_version": 1}', encoding="utf-8")

            with patch("production.ops.sync_ha.find_ha_integration_dir", return_value=ha_comp), \
                 patch("production.ops.sync_ha.DIST_DIR", dist_dir):
                success = sync_artifacts_to_ha(target_version="1.0.0")
                self.assertTrue(success)

                target_release_dir = ha_comp / HA_RELEASES_DIR / "v1.0.0"
                self.assertTrue(target_release_dir.exists())
                self.assertTrue((target_release_dir / "openhvac-mitsubishi-rev1_0-1.0.0.ota.bin").exists())
                self.assertTrue((target_release_dir / CHANNELS_MANIFEST_FILENAME).exists())
                self.assertTrue((ha_comp / CHANNELS_MANIFEST_FILENAME).exists())


if __name__ == "__main__":
    unittest.main()
