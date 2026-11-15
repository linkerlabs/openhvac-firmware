import esphome.codegen as cg
import esphome.config_validation as cv
import esphome.loader as loader
from esphome.core import CORE
from esphome.components import uart, climate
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

CONF_UART_ID = "uart_id"
CONF_UART_PORT = "uart_port"
CONF_CLIMATE_ID = "climate_id"

CONF_FIRMWARE_VERSION = "firmware_version"
CONF_BRAND = "brand"
CONF_BOARD_NAME = "board_name"
CONF_BOARD_REV = "board_rev"
CONF_HVAC_INTEGRATION = "hvac_integration"
CONF_HVAC_LIB_VERSION = "hvac_lib_version"
CONF_HVAC_TX_PIN = "hvac_tx_pin"
CONF_HVAC_RX_PIN = "hvac_rx_pin"
CONF_STATUS_LED_PIN = "status_led_pin"
CONF_RAIL_ADC_PIN = "rail_adc_pin"
CONF_DIAG_TX_PIN = "diag_tx_pin"
CONF_DIAG_RX_PIN = "diag_rx_pin"
CONF_DIAGNOSTIC_TAGS = "diagnostic_tags"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(OpenHVACCore),
        cv.Optional(CONF_UART_ID): cv.use_id(uart.UARTComponent),
        cv.Optional(CONF_UART_PORT, default=1): cv.int_,
        cv.Optional(CONF_CLIMATE_ID): cv.use_id(climate.Climate),
        cv.Optional(CONF_FIRMWARE_VERSION, default="unknown"): cv.string,
        cv.Optional(CONF_BRAND, default="unknown"): cv.string,
        cv.Optional(CONF_BOARD_NAME, default="openhvac"): cv.string,
        cv.Optional(CONF_BOARD_REV, default="1.0"): cv.string,
        cv.Optional("board_version"): cv.string,  # Backward compatibility alias
        cv.Optional(CONF_HVAC_INTEGRATION, default="generic"): cv.string,
        cv.Optional(CONF_HVAC_LIB_VERSION, default=""): cv.string,
        cv.Optional(CONF_DIAGNOSTIC_TAGS, default=""): cv.string,
        cv.Optional(CONF_HVAC_TX_PIN, default=""): cv.string,
        cv.Optional(CONF_HVAC_RX_PIN, default=""): cv.string,
        cv.Optional(CONF_STATUS_LED_PIN, default=""): cv.string,
        cv.Optional(CONF_RAIL_ADC_PIN, default=""): cv.string,
        cv.Optional(CONF_DIAG_TX_PIN, default=""): cv.string,
        cv.Optional(CONF_DIAG_RX_PIN, default=""): cv.string,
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

    if CONF_UART_ID in config:
        uart_comp = await cg.get_variable(config[CONF_UART_ID])
        cg.add(var.set_uart(uart_comp))

    if CONF_UART_PORT in config:
        cg.add(var.set_uart_port(config[CONF_UART_PORT]))

    if CONF_CLIMATE_ID in config:
        climate_comp = await cg.get_variable(config[CONF_CLIMATE_ID])
        cg.add(var.set_climate(climate_comp))

    cg.add_define("OPENHVAC_BRAND", config[CONF_BRAND])
    cg.add_define("OPENHVAC_FIRMWARE_VERSION", config[CONF_FIRMWARE_VERSION])
    cg.add_define("OPENHVAC_BOARD_NAME", config[CONF_BOARD_NAME])

    cg.add(var.set_firmware_version(config[CONF_FIRMWARE_VERSION]))
    cg.add(var.set_brand(config[CONF_BRAND]))
    board_rev = config.get(CONF_BOARD_REV) or config.get("board_version", "1.0")
    cg.add(var.set_board_profile(config[CONF_BOARD_NAME], board_rev))
    cg.add(var.set_hvac_library(config[CONF_HVAC_INTEGRATION], config[CONF_HVAC_LIB_VERSION]))
    if CONF_DIAGNOSTIC_TAGS in config and config[CONF_DIAGNOSTIC_TAGS]:
        cg.add(var.set_diagnostic_tags(config[CONF_DIAGNOSTIC_TAGS]))
    cg.add(
        var.set_hardware_pins(
            config[CONF_HVAC_TX_PIN],
            config[CONF_HVAC_RX_PIN],
            config[CONF_STATUS_LED_PIN],
            config[CONF_RAIL_ADC_PIN],
            config[CONF_DIAG_TX_PIN],
            config[CONF_DIAG_RX_PIN],
        )
    )
