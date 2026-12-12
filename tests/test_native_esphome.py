"""The host ESPHome is used only when it runs and matches the pinned version."""
import subprocess
import unittest
from unittest.mock import patch

from toolchain import native_esphome


def _probe(version: str):
    return subprocess.CompletedProcess([], 0, stdout=f"Version: {version}\n", stderr="")


BROKEN = subprocess.CompletedProcess([], 1, stdout="", stderr="ModuleNotFoundError")


class NativeEsphomeTest(unittest.TestCase):
    def setUp(self):
        patcher = patch.object(native_esphome.shutil, "which", return_value="esphome")
        patcher.start()
        self.addCleanup(patcher.stop)

    def _find(self, run):
        with patch.dict(native_esphome.os.environ, {"PYTHONUSERBASE": "elsewhere"}), \
             patch.object(native_esphome.subprocess, "run", side_effect=run):
            return native_esphome.find_native_esphome("1.2.3")

    def test_foreign_user_base_is_dropped_when_it_breaks_the_cli(self):
        cli, env, why = self._find(lambda *a, **k: BROKEN if "PYTHONUSERBASE" in k["env"] else _probe("1.2.3"))
        self.assertEqual((cli, why), ("esphome", ""))
        self.assertNotIn("PYTHONUSERBASE", env)

    def test_a_working_environment_is_kept(self):
        _, env, _ = self._find(lambda *a, **k: _probe("1.2.3"))
        self.assertEqual(env["PYTHONUSERBASE"], "elsewhere")

    def test_another_version_is_refused(self):
        cli, _, why = self._find(lambda *a, **k: _probe("9.9.9"))
        self.assertIsNone(cli)
        self.assertIn("9.9.9", why)

    def test_a_cli_that_never_runs_is_refused(self):
        cli, _, why = self._find(lambda *a, **k: BROKEN)
        self.assertEqual((cli, why), (None, "host ESPHome does not run"))


if __name__ == "__main__":
    unittest.main()
