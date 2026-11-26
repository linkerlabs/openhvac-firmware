"""Ensure the ESPHome Docker tag is pinned to an exact version, everywhere."""

import re
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from toolchain.config import (
    DEFAULT_DOCKER_IMAGE,
    DEFAULT_ESPHOME_TAG,
    REPO_ROOT,
)

WORKFLOW_DIR = REPO_ROOT / ".github" / "workflows"


class TestEsphomePin(unittest.TestCase):
    def test_default_tag_is_exact_version(self):
        self.assertRegex(DEFAULT_ESPHOME_TAG, r"^\d{4}\.\d+\.\d+$")

    def test_workflows_use_the_pinned_image(self):
        expected = f"{DEFAULT_DOCKER_IMAGE}:{DEFAULT_ESPHOME_TAG}"
        for workflow in sorted(WORKFLOW_DIR.glob("*.yml")):
            text = workflow.read_text(encoding="utf-8")
            for image in re.findall(r"ghcr\.io/esphome/esphome:[\w.\-]+", text):
                with self.subTest(workflow=workflow.name):
                    self.assertEqual(image, expected)


if __name__ == "__main__":
    unittest.main()
