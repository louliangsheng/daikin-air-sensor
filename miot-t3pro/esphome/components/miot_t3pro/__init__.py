import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import esp32_ble
from esphome.const import CONF_ID

CODEOWNERS = ["@local"]
DEPENDENCIES = ["esp32_ble", "esp32_ble_server"]

CONF_REPORT_INTERVAL = "report_interval"

miot_t3pro_ns = cg.esphome_ns.namespace("miot_t3pro")
MiotT3Pro = miot_t3pro_ns.class_("MiotT3Pro", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(MiotT3Pro),
        cv.GenerateID(esp32_ble.CONF_BLE_ID): cv.use_id(esp32_ble.ESP32BLE),
        cv.Optional(CONF_REPORT_INTERVAL, default="15s"): cv.positive_time_period_milliseconds,
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    ble = await cg.get_variable(config[esp32_ble.CONF_BLE_ID])
    esp32_ble.register_gatts_event_handler(ble, var)
    cg.add(var.set_report_interval(config[CONF_REPORT_INTERVAL]))
