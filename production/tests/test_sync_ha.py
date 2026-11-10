import json
import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from toolchain.sync_ha import (
    find_ha_integration_dir,
    sync_artifacts_to_ha,
)


class TestSyncHA(unittest.TestCase):
    def test_find_ha_integration_dir_env(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            ha_path = Path(tmpdir)
            comp_path = ha_path / "custom_components" / "linkerlabs"
            comp_path.mkdir(parents=True)
            with patch.dict(os.environ, {"HA_OPENHVAC_DIR": str(ha_path)}):
                res = find_ha_integration_dir()
                self.assertEqual(res, comp_path)

    def test_sync_artifacts_to_ha_mock(self):
        with tempfile.TemporaryDirectory() as tmpdir:
            root = Path(tmpdir)
            ha_comp = root / "ha-openhvac" / "custom_components" / "linkerlabs"
            ha_comp.mkdir(parents=True)

            dist_dir = root / "dist"
            dist_dir.mkdir(parents=True)
            brand_dir = dist_dir / "mitsubishi"
            brand_dir.mkdir(parents=True)
            ota_file = brand_dir / "openhvac-mitsubishi-rev1_0-1.0.0.ota.bin"
            ota_file.write_bytes(b"dummy_ota_payload")

            manifest = {
                "schema_version": "1.0",
                "brands": {
                    "mitsubishi": {
                        "version": "1.0.0",
                        "home_assistant_ota": {
                            "file": "openhvac-mitsubishi-rev1_0-1.0.0.ota.bin",
                            "path": "dist/mitsubishi/openhvac-mitsubishi-rev1_0-1.0.0.ota.bin",
                            "sha256": "abc123",
                        },
                    }
                },
            }
            manifest_file = dist_dir / "release_manifest.json"
            manifest_file.write_text(json.dumps(manifest), encoding="utf-8")

            with patch("toolchain.sync_ha.find_ha_integration_dir", return_value=ha_comp), \
                 patch("toolchain.sync_ha.DIST_DIR", dist_dir):
                success = sync_artifacts_to_ha(target_version="1.0.0")
                self.assertTrue(success)

                target_release_dir = ha_comp / "releases" / "v1.0.0"
                self.assertTrue(target_release_dir.exists())
                self.assertTrue((target_release_dir / "openhvac-mitsubishi-rev1_0-1.0.0.ota.bin").exists())
                self.assertTrue((target_release_dir / "release_manifest.json").exists())
                self.assertTrue((ha_comp / "release_manifest.json").exists())


if __name__ == "__main__":
    unittest.main()
