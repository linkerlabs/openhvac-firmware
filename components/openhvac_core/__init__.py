import importlib.resources
from pathlib import Path
from esphome import pins
import esphome.codegen as cg
import esphome.config_validation as cv
import esphome.final_validate as fv
import esphome.loader as loader
from esphome.core import CORE
from esphome.components import climate
from esphome.components.logger import request_log_listener
from esphome.const import (
    CONF_ID,
    CONF_MODE,
    CONF_OUTPUT,
    CONF_PLATFORM,
    CONF_PORT,
)

# Enable recursive file discovery for openhvac_core so ESPHome automatically
# packages and compiles all headers and sources in modules/ and nested subpackages.
_orig_manifest_init = loader.ComponentManifest.__init__

def _patched_manifest_init(self, module, recursive_sources=False):
    if getattr(module, "__name__", "").endswith("openhvac_core"):
        recursive_sources = True
    _orig_manifest_init(self, module, recursive_sources)

loader.ComponentManifest.__init__ = _patched_manifest_init

_orig_resources = loader.ComponentManifest.resources

def _walk_manifest_dir(entry, prefix=""):
    for item in entry.iterdir():
        if item.name == "__pycache__":
            continue
        rel = f"{prefix}/{item.name}" if prefix else item.name
        if item.is_file():
            yield item, rel
        elif item.is_dir():
            if item.joinpath("__init__.py").is_file():
                continue
            yield from _walk_manifest_dir(item, rel)

def _patched_resources(self):
    if not self.recursive_sources:
        return _orig_resources.fget(self)

    ret = []
    filter_func = getattr(self.module, "FILTER_SOURCE_FILES", None)
    excluded = set(filter_func()) if filter_func else set()
    root = importlib.resources.files(self.package)

    for child in root.iterdir():
        name = child.name
        if child.is_file():
            if Path(name).suffix not in loader.SOURCE_FILE_EXTENSIONS or name in excluded:
                continue
            ret.append(loader.FileResource(self.package, name))
        elif child.is_dir() and name != "__pycache__":
            if child.joinpath("__init__.py").is_file():
                continue
            for sub, rel in _walk_manifest_dir(child, name):
                if Path(sub.name).suffix not in loader.SOURCE_FILE_EXTENSIONS or rel in excluded:
                    continue
                ret.append(loader.FileResource(self.package, rel))

    return ret

loader.ComponentManifest.resources = property(_patched_resources)

CODEOWNERS = ["@openhvac"]

openhvac_core_ns = cg.esphome_ns.namespace("openhvac_core")
OpenHVACCore = openhvac_core_ns.class_("OpenHVACCore", cg.Component)

# Pin of ESPHome's status_led (`pin: {openhvac_board_led: true}`): the LED pin of the board found at boot, from
# modules/hardware/board_variants.h. No GPIO number here, so ESPHome itself configures none.
CONF_BOARD_LED = "openhvac_board_led"
BoardLedPin = openhvac_core_ns.class_("BoardLedPin", cg.GPIOPin)
BOARD_LED_PIN_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(BoardLedPin),
        cv.Required(CONF_BOARD_LED): cv.boolean,
        cv.Optional(CONF_MODE): cv.Schema({cv.Optional(CONF_OUTPUT): cv.boolean}),
    }
)


@pins.PIN_SCHEMA_REGISTRY.register(CONF_BOARD_LED, BOARD_LED_PIN_SCHEMA)
async def board_led_pin_to_code(config):
    return cg.new_Pvariable(config[CONF_ID])


CONF_CLIMATE_ID = "climate_id"

CONF_FIRMWARE_VERSION = "firmware_version"
CONF_BRAND = "brand"
CONF_HVAC_INTEGRATION = "hvac_integration"
CONF_HVAC_LIB_VERSION = "hvac_lib_version"
CONF_DIAGNOSTIC_TAGS = "diagnostic_tags"
CONF_FAULT_INJECTION = "fault_injection"
CONF_HVAC_BAUD_RATE = "hvac_baud_rate"
CONF_HVAC_PARITY = "hvac_parity"
CONF_HVAC_STOP_BITS = "hvac_stop_bits"

# Parity encoding shared with the C++ recipe layer (HvacProtocolConfig::parity)
HVAC_PARITY_CODES = {"NONE": 0, "EVEN": 1, "ODD": 2}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(OpenHVACCore),
        cv.Optional(CONF_CLIMATE_ID): cv.use_id(climate.Climate),
        cv.Optional(CONF_FIRMWARE_VERSION, default="unknown"): cv.string,
        cv.Optional(CONF_BRAND, default="unknown"): cv.string,
        cv.Optional(CONF_HVAC_INTEGRATION, default="generic"): cv.string,
        cv.Optional(CONF_HVAC_LIB_VERSION, default=""): cv.string,
        cv.Optional(CONF_DIAGNOSTIC_TAGS, default=""): cv.string,
        cv.Optional(CONF_FAULT_INJECTION, default="none"): cv.string,
        # Compiled UART profile of the brand (recipe base). Required: no defaults, fail fast.
        cv.Required(CONF_HVAC_BAUD_RATE): cv.int_range(min=1200, max=115200),
        cv.Required(CONF_HVAC_PARITY): cv.one_of(*HVAC_PARITY_CODES, upper=True),
        cv.Required(CONF_HVAC_STOP_BITS): cv.one_of(1, 2, int=True),
    }
).extend(cv.COMPONENT_SCHEMA)


def _final_validate(config):
    """The dongle has no USB: native OTA (port 3232) is its only update path, so the build must fail without it."""
    full_config = fv.full_config.get()
    ota_entries = full_config.get("ota") or []
    if not any(isinstance(entry, dict) and entry.get(CONF_PLATFORM) == "esphome" for entry in ota_entries):
        raise cv.Invalid(
            "openhvac_core requires 'ota: - platform: esphome' (port 3232). The device has no USB port, so a "
            "firmware without native OTA could never be updated again and would need the factory jig. "
            "Restore the 'ota:' block of yaml/services/common.yaml."
        )
    # Diagnostic port (8888): the listener, the served client and two pending handshakes of a keyed unit. Registered so
    # it never takes sockets the API or OTA servers count on.
    from esphome.components import socket

    socket.consume_sockets(1, "openhvac_core", socket.SocketType.TCP_LISTEN)(config)
    socket.consume_sockets(3, "openhvac_core")(config)
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    # Request an ESPHome log listener slot so our callback is registered in StaticVector
    request_log_listener()

    # Ensure openhvac_core root is in compiler include search path for all translation units
    cg.add_build_flag("-Isrc/esphome/components/openhvac_core")

    if CORE.is_esp32:
        from esphome.components.esp32 import include_builtin_idf_component
        include_builtin_idf_component("esp_adc")
        include_builtin_idf_component("bootloader_support")
        include_builtin_idf_component("app_update")

        # OpenHVAC is the authoritative dual-bank boot supervisor (replacing safe_mode).
        # Contractually instruct ESPHome HAL (esp32/hal.cpp) to leave newly flashed
        # partitions unvalidated, preserving native ESP-IDF otadata probation.
        cg.add_define("USE_OTA_ROLLBACK")

        # OTA brand guard: listen for OTA_COMPLETED from native (port 3232) and web_server OTA so a wrong-brand or
        # descriptor-less image is reverted before the reboot. Defines USE_OTA_STATE_LISTENER.
        from esphome.components import ota as esphome_ota
        esphome_ota.request_ota_state_listeners()

        # Wi-Fi gate of the OTA probation: read ESPHome's own scan results (full, unfiltered, one listener slot) instead of
        # scanning ourselves, which would corrupt the wifi component's retry state machine.
        from esphome.components import wifi as esphome_wifi
        esphome_wifi.request_wifi_scan_results()
        esphome_wifi.request_wifi_scan_results_listener()

        # OTA transport gate of the probation: hand the native OTA component to the core so the probation can prove the
        # update path is alive (registered, not failed) before it seals an image.
        for ota_entry in CORE.config.get("ota") or []:
            if isinstance(ota_entry, dict) and ota_entry.get(CONF_PLATFORM) == "esphome":
                ota_var = await cg.get_variable(ota_entry[CONF_ID])
                cg.add(var.set_ota_component(ota_var, ota_entry.get(CONF_PORT, 3232)))
                cg.add(var.set_ota_lock_target(ota_var))
                break

        # Kernel sandbox: intercept and block rogue reconfigurations of console UART0 & system GPIOs
        # All operations on designated HVAC UARTs (UART1 / UART2, GPIO16/17) remain 100% permitted.
        cg.add_build_flag("-Wl,--wrap=uart_param_config")
        cg.add_build_flag("-Wl,--wrap=uart_set_pin")
        cg.add_build_flag("-Wl,--wrap=uart_set_baudrate")
        cg.add_build_flag("-Wl,--wrap=uart_set_line_inverse")
        cg.add_build_flag("-Wl,--wrap=uart_driver_delete")
        cg.add_build_flag("-Wl,--wrap=gpio_reset_pin")

    if CONF_CLIMATE_ID in config:
        climate_comp = await cg.get_variable(config[CONF_CLIMATE_ID])
        cg.add(var.telemetry().set_climate(climate_comp))
        cg.add(var.set_hvac_component(climate_comp))
        cg.add(var.set_hvac_climate(climate_comp))

    cg.add_define("OPENHVAC_BRAND", config[CONF_BRAND])
    cg.add_define("OPENHVAC_FIRMWARE_VERSION", config[CONF_FIRMWARE_VERSION])
    cg.add_define("OPENHVAC_HVAC_INTEGRATION", config[CONF_HVAC_INTEGRATION])
    cg.add_define("OPENHVAC_HVAC_LIB_VERSION", config[CONF_HVAC_LIB_VERSION])

    fault_type = config.get(CONF_FAULT_INJECTION, "none")
    if fault_type and fault_type != "none":
        cg.add_define("OPENHVAC_FAULT_INJECTION")
        cg.add_define(f"OPENHVAC_FAULT_{fault_type.upper()}")

    cg.add(var.bus().set_brand(config[CONF_BRAND]))
    cg.add(
        var.bus().set_compiled_base(
            config[CONF_HVAC_BAUD_RATE],
            HVAC_PARITY_CODES[config[CONF_HVAC_PARITY]],
            config[CONF_HVAC_STOP_BITS],
        )
    )
    if CONF_DIAGNOSTIC_TAGS in config and config[CONF_DIAGNOSTIC_TAGS]:
        cg.add(var.telemetry().set_diagnostic_tags(config[CONF_DIAGNOSTIC_TAGS]))
