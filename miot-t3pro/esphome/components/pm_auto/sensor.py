import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import i2c, sensor
from esphome.const import (
    CONF_ID,
    CONF_PM_2_5,
    DEVICE_CLASS_PM25,
    STATE_CLASS_MEASUREMENT,
    UNIT_MICROGRAMS_PER_CUBIC_METER,
)

DEPENDENCIES = ["i2c"]

PM25Auto = cg.esphome_ns.namespace("pm_auto").class_(
    "PM25Auto", cg.PollingComponent, i2c.I2CDevice
)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(PM25Auto),
            cv.Required(CONF_PM_2_5): sensor.sensor_schema(
                device_class=DEVICE_CLASS_PM25,
                state_class=STATE_CLASS_MEASUREMENT,
                unit_of_measurement=UNIT_MICROGRAMS_PER_CUBIC_METER,
                accuracy_decimals=0,
            ),
        }
    )
    .extend(cv.polling_component_schema("15s"))
    .extend(i2c.i2c_device_schema(0x28))
)


async def to_code(config):
    var = await i2c.new_i2c_component(config)
    pm25 = await sensor.new_sensor(config[CONF_PM_2_5])
    cg.add(var.set_pm25_sensor(pm25))
