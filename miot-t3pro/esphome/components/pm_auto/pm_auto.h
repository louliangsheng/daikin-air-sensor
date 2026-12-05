#pragma once

#include "esphome/components/i2c/i2c.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"
#include "pm_auto_frame.h"

namespace esphome::pm_auto {

class PM25Auto final : public PollingComponent, public i2c::I2CDevice {
 public:
  void set_pm25_sensor(sensor::Sensor *sensor) { this->pm25_sensor_ = sensor; }
  void update() override;

 private:
  FrameDetector detector_;
  sensor::Sensor *pm25_sensor_{nullptr};
};

}  // namespace esphome::pm_auto
