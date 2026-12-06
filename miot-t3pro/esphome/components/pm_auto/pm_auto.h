#pragma once

#include "esphome/components/i2c/i2c.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"
#include "pm_auto_frame.h"

namespace esphome::pm_auto {

class PM25Auto final : public PollingComponent, public i2c::I2CDevice {
 public:
  void set_pm25_sensor(sensor::Sensor *sensor) { this->pm25_sensor_ = sensor; }
  void set_interval_minutes(float minutes);
  void update() override;

 private:
  enum class Mode : uint8_t { UNKNOWN = 0, CLOSED = 1, CONTINUOUS = 3, DYNAMIC = 5 };

  bool set_mode_(Mode mode, uint16_t parameter = 0);
  bool read_sample_(uint16_t &pm25);
  void update_continuous_(uint32_t now);
  void update_periodic_(uint32_t now);

  FrameDetector detector_;
  sensor::Sensor *pm25_sensor_{nullptr};
  Mode mode_{Mode::UNKNOWN};
  uint32_t interval_ms_{0};
  uint32_t cycle_started_ms_{0};
  uint32_t last_continuous_read_ms_{0};
  bool has_cycle_{false};
  bool saw_measuring_{false};
  bool sample_published_{false};
};

}  // namespace esphome::pm_auto
