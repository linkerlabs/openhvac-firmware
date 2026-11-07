import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import uart, climate
from esphome.const import CONF_ID

DEPENDENCIES = ["uart"]
CODEOWNERS = ["@openhvac"]

openhvac_diag_ns = cg.esphome_ns.namespace("openhvac_diag")
OpenHVACDiag = openhvac_diag_ns.class_("OpenHVACDiag", cg.Component)

CONF_UART_ID = "uart_id"
CONF_CLIMATE_ID = "climate_id"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(OpenHVACDiag),
        cv.Optional(CONF_UART_ID): cv.use_id(uart.UARTComponent),
        cv.Optional(CONF_CLIMATE_ID): cv.use_id(climate.Climate),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    if CONF_UART_ID in config:
        uart_comp = await cg.get_variable(config[CONF_UART_ID])
        cg.add(var.set_uart(uart_comp))

    if CONF_CLIMATE_ID in config:
        climate_comp = await cg.get_variable(config[CONF_CLIMATE_ID])
        cg.add(var.set_climate(climate_comp))
