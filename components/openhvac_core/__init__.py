import esphome.codegen as cg
import esphome.config_validation as cv
import esphome.loader as loader
from esphome.core import CORE
from esphome.components import climate
from esphome.components.logger import request_log_listener
from esphome.const import CONF_ID

# Enable recursive file discovery for openhvac_core so ESPHome automatically
# packages and compiles all headers and sources in modules/
_orig_manifest_init = loader.ComponentManifest.__init__

def _patched_manifest_init(self, module, recursive_sources=False):
    if getattr(module, "__name__", "").endswith("openhvac_core"):
        recursive_sources = True
    _orig_manifest_init(self, module, recursive_sources)

loader.ComponentManifest.__init__ = _patched_manifest_init

CODEOWNERS = ["@openhvac"]

openhvac_core_ns = cg.esphome_ns.namespace("openhvac_core")
OpenHVACCore = openhvac_core_ns.class_("OpenHVACCore", cg.Component)

CONF_CLIMATE_ID = "climate_id"

CONF_FIRMWARE_VERSION = "firmware_version"
CONF_BRAND = "brand"
CONF_BOARD_NAME = "board_name"
CONF_BOARD_REV = "board_rev"
CONF_HVAC_INTEGRATION = "hvac_integration"
CONF_HVAC_LIB_VERSION = "hvac_lib_version"
CONF_DIAGNOSTIC_TAGS = "diagnostic_tags"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(OpenHVACCore),
        cv.Optional(CONF_CLIMATE_ID): cv.use_id(climate.Climate),
        cv.Optional(CONF_FIRMWARE_VERSION, default="unknown"): cv.string,
        cv.Optional(CONF_BRAND, default="unknown"): cv.string,
        cv.Optional(CONF_BOARD_NAME, default="openhvac"): cv.string,
        cv.Optional(CONF_BOARD_REV, default="1.0"): cv.string,
        cv.Optional("board_version"): cv.string,  # Backward compatibility alias
        cv.Optional(CONF_HVAC_INTEGRATION, default="generic"): cv.string,
        cv.Optional(CONF_HVAC_LIB_VERSION, default=""): cv.string,
        cv.Optional(CONF_DIAGNOSTIC_TAGS, default=""): cv.string,
    }
).extend(cv.COMPONENT_SCHEMA)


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

        # Kernel sandbox: intercept and block rogue reconfigurations of console UART0 & system GPIOs
        # All operations on designated HVAC UARTs (UART1 / UART2, GPIO16/17) remain 100% permitted.
        cg.add_build_flag("-Wl,--wrap=uart_param_config")
        cg.add_build_flag("-Wl,--wrap=uart_set_pin")
        cg.add_build_flag("-Wl,--wrap=uart_set_baudrate")
        cg.add_build_flag("-Wl,--wrap=uart_driver_delete")
        cg.add_build_flag("-Wl,--wrap=gpio_reset_pin")

    if CONF_CLIMATE_ID in config:
        climate_comp = await cg.get_variable(config[CONF_CLIMATE_ID])
        cg.add(var.telemetry().set_climate(climate_comp))

    board_rev = config.get(CONF_BOARD_REV) or config.get("board_version", "1.0")
    cg.add_define("OPENHVAC_BRAND", config[CONF_BRAND])
    cg.add_define("OPENHVAC_FIRMWARE_VERSION", config[CONF_FIRMWARE_VERSION])
    cg.add_define("OPENHVAC_BOARD_NAME", config[CONF_BOARD_NAME])
    cg.add_define("OPENHVAC_BOARD_REV", board_rev)
    cg.add_define("OPENHVAC_HVAC_INTEGRATION", config[CONF_HVAC_INTEGRATION])
    cg.add_define("OPENHVAC_HVAC_LIB_VERSION", config[CONF_HVAC_LIB_VERSION])

    cg.add(var.identity().set_compiled_profile(config[CONF_BOARD_NAME], board_rev))
    if CONF_DIAGNOSTIC_TAGS in config and config[CONF_DIAGNOSTIC_TAGS]:
        cg.add(var.telemetry().set_diagnostic_tags(config[CONF_DIAGNOSTIC_TAGS]))
