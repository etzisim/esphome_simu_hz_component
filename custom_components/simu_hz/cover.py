import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import cover, remote_transmitter
from esphome.const import CONF_ID

DEPENDENCIES = ["remote_transmitter"]

simu_ns = cg.esphome_ns.namespace("simu_hz")
SimuHzCover = simu_ns.class_("SimuHzCover", cover.Cover, cg.Component)

CONF_TRANSMITTER_ID = "transmitter_id"
CONF_ADDRESS = "address"
CONF_ROLLING_CODE = "rolling_code"
CONF_REPEAT = "repeat"

CONFIG_SCHEMA = cover.COVER_SCHEMA.extend(
    {
        cv.GenerateID(): cv.declare_id(SimuHzCover),
        cv.Required(CONF_TRANSMITTER_ID): cv.use_id(remote_transmitter.RemoteTransmitterComponent),
        cv.Required(CONF_ADDRESS): cv.uint32_t,
        cv.Optional(CONF_ROLLING_CODE, default=1): cv.uint16_t,
        cv.Optional(CONF_REPEAT, default=4): cv.int_range(min=1, max=15),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await cover.register_cover(var, config)

    tx = await cg.get_variable(config[CONF_TRANSMITTER_ID])
    cg.add(var.set_transmitter(tx))
    cg.add(var.set_address(config[CONF_ADDRESS]))
    cg.add(var.set_rolling_code(config[CONF_ROLLING_CODE]))
    cg.add(var.set_repeat(config[CONF_REPEAT]))
