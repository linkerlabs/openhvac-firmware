# TEST ONLY: fault climate used by fault builds (see yaml/fault/hvac_fault.yaml). Never part of a release image.
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import climate

AUTO_LOAD = ["climate"]

ns = cg.esphome_ns.namespace("openhvac_fault_climate")
FaultClimate = ns.class_("FaultClimate", climate.Climate, cg.PollingComponent)
FaultMode = ns.enum("FaultMode", is_class=True)

CONF_FAULT_MODE = "fault_mode"
MODES = {
    "hvac_hang_early": FaultMode.HANG_EARLY,
    "hvac_hang_late": FaultMode.HANG_LATE,
    "hvac_hang_timer": FaultMode.HANG_TIMER,
    "hvac_hang_periodic": FaultMode.HANG_PERIODIC,
    "hvac_control_probe": FaultMode.CONTROL_PROBE,
}

CONFIG_SCHEMA = (
    climate.climate_schema(FaultClimate)
    .extend({cv.Required(CONF_FAULT_MODE): cv.enum(MODES, lower=True)})
    .extend(cv.polling_component_schema("2s"))
)


async def to_code(config):
    var = await climate.new_climate(config)
    await cg.register_component(var, config)
    cg.add(var.set_fault_mode(config[CONF_FAULT_MODE]))
