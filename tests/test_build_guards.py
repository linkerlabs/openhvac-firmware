"""Build guards for the no-USB recovery paths: each guard has a good fixture that passes and bad fixtures that fail with a
message that says WHAT broke, WHY it matters and HOW to fix it."""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from toolchain.build_guards import (
    BuildGuardError,
    check_defines,
    check_hal_rollback,
    check_lan_attack_surface,
    check_nvs_partition,
    check_ota_platform,
    check_recovery_ap_and_portal,
    check_sdkconfig,
    parse_partition_table,
    top_level_block,
)

REPO_ROOT = Path(__file__).resolve().parent.parent

GOOD_COMMON = """\
ota:
  - platform: esphome
    port: 3232
  - platform: web_server

wifi:
  reboot_timeout: 0s
  ap:
    ssid: "${friendly_name} Setup"
  fast_connect: true

captive_portal:
  compression: gzip
"""

GOOD_PARTITIONS = """\
# Name,          Type, SubType, Offset,   Size,     Flags
nvs,             data, nvs,     0x9000,   0x5000,
otadata,         data, ota,     0xe000,   0x2000,
ota_0,           app,  ota_0,   0x10000,  0x1F0000,
ota_1,           app,  ota_1,   0x200000, 0x1F0000,
factory_data,    0x40, 0x00,    0x3FF000, 0x1000,   readonly
"""

GOOD_SDKCONFIG = """\
CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
# CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK is not set
CONFIG_ESP_TASK_WDT_EN=y
CONFIG_ESP_TASK_WDT_PANIC=y
CONFIG_APP_ROLLBACK_ENABLE=y
"""

GOOD_DEFINES = """\
#define USE_OTA
#define USE_OTA_ROLLBACK
#define USE_OTA_STATE_LISTENER
"""


def failure_text(callable_, *args) -> str:
    try:
        callable_(*args)
    except BuildGuardError as exc:
        return str(exc)
    raise AssertionError("the guard did not fail")


def assert_explains(testcase: unittest.TestCase, message: str) -> None:
    for part in ("WHAT:", "WHY:", "FIX:"):
        testcase.assertIn(part, message)


class TestYamlHelpers(unittest.TestCase):
    def test_top_level_block_ignores_comments_and_stops_at_next_key(self):
        text = "# wifi:\nwifi:\n  ap:\n    ssid: x\n# note\nother:\n  a: 1\n"
        self.assertEqual(top_level_block(text, "wifi"), ["  ap:", "    ssid: x", "# note"])
        self.assertIsNone(top_level_block("# captive_portal:\n", "captive_portal"))


class TestRecoveryApAndPortal(unittest.TestCase):
    def test_good_configuration_passes(self):
        self.assertIsNone(check_recovery_ap_and_portal([GOOD_COMMON]))

    def test_split_across_package_files_passes(self):
        self.assertIsNone(check_recovery_ap_and_portal(["wifi:\n  ap:\n    ssid: x\n", "captive_portal:\n"]))

    def test_missing_ap_fails(self):
        message = failure_text(check_recovery_ap_and_portal, [GOOD_COMMON.replace("  ap:\n    ssid: \"${friendly_name} Setup\"\n", "")])
        self.assertIn("wifi: ap:", message)
        assert_explains(self, message)

    def test_commented_out_ap_fails(self):
        message = failure_text(check_recovery_ap_and_portal,
                               [GOOD_COMMON.replace("  ap:\n", "  # ap:\n").replace("    ssid:", "    # ssid:")])
        assert_explains(self, message)

    def test_missing_wifi_block_fails(self):
        assert_explains(self, failure_text(check_recovery_ap_and_portal, ["captive_portal:\n"]))

    def test_missing_captive_portal_fails(self):
        message = failure_text(check_recovery_ap_and_portal, [GOOD_COMMON.replace("captive_portal:\n  compression: gzip\n", "")])
        self.assertIn("captive_portal", message)
        assert_explains(self, message)

    def test_real_common_yaml_passes(self):
        text = (REPO_ROOT / "yaml" / "services" / "common.yaml").read_text(encoding="utf-8")
        self.assertIsNone(check_recovery_ap_and_portal([text]))


class TestOtaPlatform(unittest.TestCase):
    def test_good_configuration_passes(self):
        self.assertIsNone(check_ota_platform([GOOD_COMMON]))

    def test_missing_ota_block_fails(self):
        message = failure_text(check_ota_platform, ["wifi:\n  ap:\n"])
        self.assertIn("platform: esphome", message)
        assert_explains(self, message)

    def test_web_server_only_fails(self):
        assert_explains(self, failure_text(check_ota_platform, ["ota:\n  - platform: web_server\n"]))

    def test_wrong_port_fails(self):
        text = GOOD_COMMON.replace("port: 3232", "port: 8266")
        message = failure_text(check_ota_platform, [text])
        self.assertIn("8266", message)
        assert_explains(self, message)

    def test_real_common_yaml_passes(self):
        text = (REPO_ROOT / "yaml" / "services" / "common.yaml").read_text(encoding="utf-8")
        self.assertIsNone(check_ota_platform([text]))


class TestLanAttackSurface(unittest.TestCase):
    GOOD = 'api:\n  encryption:\nota:\n  - platform: esphome\n    port: 3232\n    password: ""\n  - platform: web_server\n'

    def test_good_configuration_passes(self):
        self.assertIsNone(check_lan_attack_surface([self.GOOD]))

    def test_missing_encryption_fails(self):
        assert_explains(self, failure_text(check_lan_attack_surface, [self.GOOD.replace("  encryption:\n", "")]))

    def test_missing_or_built_in_password_fails(self):
        for replacement in ("", '    password: "secret"\n'):
            text = self.GOOD.replace('    password: ""\n', replacement)
            assert_explains(self, failure_text(check_lan_attack_surface, [text]))

    def test_web_server_component_fails(self):
        assert_explains(self, failure_text(check_lan_attack_surface, [self.GOOD + "web_server:\n  port: 80\n"]))

    def test_real_common_yaml_passes(self):
        text = (REPO_ROOT / "yaml" / "services" / "common.yaml").read_text(encoding="utf-8")
        self.assertIsNone(check_lan_attack_surface([text]))


class TestNvsPartition(unittest.TestCase):
    def test_good_table_passes(self):
        self.assertIsNone(check_nvs_partition(GOOD_PARTITIONS, GOOD_PARTITIONS))

    def test_parse_partition_table(self):
        table = parse_partition_table(GOOD_PARTITIONS)
        self.assertEqual(table["nvs"], (0x9000, 0x5000))
        self.assertEqual(table["ota_1"], (0x200000, 0x1F0000))

    def test_moved_nvs_fails(self):
        moved = GOOD_PARTITIONS.replace("0x9000,   0x5000", "0xA000,   0x5000")
        message = failure_text(check_nvs_partition, moved, GOOD_PARTITIONS)
        self.assertIn("NVS", message)
        assert_explains(self, message)

    def test_resized_nvs_fails(self):
        resized = GOOD_PARTITIONS.replace("0x9000,   0x5000", "0x9000,   0x4000")
        assert_explains(self, failure_text(check_nvs_partition, resized, GOOD_PARTITIONS))

    def test_missing_nvs_fails(self):
        without = "\n".join(line for line in GOOD_PARTITIONS.splitlines() if not line.startswith("nvs"))
        assert_explains(self, failure_text(check_nvs_partition, without, GOOD_PARTITIONS))

    def test_baseline_that_drifted_from_the_shipped_layout_fails(self):
        drifted = GOOD_PARTITIONS.replace("0x9000,   0x5000", "0x9000,   0x6000")
        message = failure_text(check_nvs_partition, drifted, drifted)
        self.assertIn("devices in the field", message)
        assert_explains(self, message)

    def test_real_baseline_matches_the_shipped_layout(self):
        text = (REPO_ROOT / "yaml" / "board" / "partitions.csv").read_text(encoding="utf-8")
        self.assertIsNone(check_nvs_partition(text, text))


class TestSdkconfig(unittest.TestCase):
    def test_good_sdkconfig_passes(self):
        self.assertIsNone(check_sdkconfig(GOOD_SDKCONFIG))

    def test_bootloader_rollback_off_fails(self):
        text = GOOD_SDKCONFIG.replace("CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y", "# CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE is not set")
        message = failure_text(check_sdkconfig, text)
        self.assertIn("CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE", message)
        assert_explains(self, message)

    def test_app_rollback_off_fails(self):
        text = GOOD_SDKCONFIG.replace("CONFIG_APP_ROLLBACK_ENABLE=y\n", "")
        self.assertIn("CONFIG_APP_ROLLBACK_ENABLE", failure_text(check_sdkconfig, text))

    def test_task_wdt_panic_off_fails(self):
        text = GOOD_SDKCONFIG.replace("CONFIG_ESP_TASK_WDT_PANIC=y", "# CONFIG_ESP_TASK_WDT_PANIC is not set")
        message = failure_text(check_sdkconfig, text)
        self.assertIn("CONFIG_ESP_TASK_WDT_PANIC", message)
        assert_explains(self, message)

    def test_substring_key_does_not_satisfy_the_check(self):
        # CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE must not be satisfied by the longer name of another option
        text = GOOD_SDKCONFIG.replace("CONFIG_APP_ROLLBACK_ENABLE=y", "CONFIG_XAPP_ROLLBACK_ENABLE=y")
        self.assertIn("CONFIG_APP_ROLLBACK_ENABLE", failure_text(check_sdkconfig, text))


class TestDefines(unittest.TestCase):
    def test_good_defines_pass(self):
        self.assertIsNone(check_defines(GOOD_DEFINES))

    def test_downgrade_protection_fails(self):
        message = failure_text(check_defines, GOOD_DEFINES + "#define USE_OTA_DOWNGRADE_PROTECTION\n")
        self.assertIn("downgrade", message.lower())
        assert_explains(self, message)

    def test_missing_rollback_define_fails(self):
        message = failure_text(check_defines, "#define USE_OTA\n")
        self.assertIn("USE_OTA_ROLLBACK", message)
        assert_explains(self, message)

    def test_commented_downgrade_define_is_not_a_define(self):
        self.assertIsNone(check_defines(GOOD_DEFINES + "// #define USE_OTA_DOWNGRADE_PROTECTION\n"))


class TestHalRollback(unittest.TestCase):
    HELD_BACK = "#ifndef USE_OTA_ROLLBACK\n  esp_ota_mark_app_valid_cancel_rollback();\n#endif\n"

    def test_held_back_call_passes(self):
        self.assertIsNone(check_hal_rollback("// esp_ota_mark_app_valid_cancel_rollback()\n" + self.HELD_BACK))

    def test_call_outside_the_condition_fails(self):
        for text in ("esp_ota_mark_app_valid_cancel_rollback();\n",
                     self.HELD_BACK + "esp_ota_mark_app_valid_cancel_rollback();\n", ""):
            self.assertIn("ota-rollback-hal", failure_text(check_hal_rollback, text))


class TestHotspotPasswordStaysOffDiagnostics(unittest.TestCase):
    """ESPHome logs the setup hotspot password under the "wifi" tag: no brand may forward it to port 8888."""

    def test_no_diagnostic_tag_list_selects_wifi(self):
        root = Path(__file__).resolve().parent.parent
        lists = {}
        for path in sorted((root / "yaml").rglob("*.yaml")):
            for line in path.read_text(encoding="utf-8").splitlines():
                key, sep, value = line.strip().partition(":")
                if sep and key in ("hvac_diagnostic_tags", "diagnostic_tags") and "${" not in value:
                    lists[path.name] = [t.strip(" \t\"'[]").lower() for t in value.split(",")]
        self.assertIn("mitsubishi.yaml", lists)
        self.assertIn("hisense.yaml", lists)
        for name, tags in lists.items():
            for tag in tags:
                prefix = tag[:-1] if tag.endswith("*") else None
                selects = tag == "wifi" or tag.startswith("wifi.") or bool(prefix and "wifi".startswith(prefix))
                self.assertFalse(selects, f"{name}: diagnostic tag '{tag}' would forward the wifi log")

if __name__ == "__main__":
    unittest.main()
