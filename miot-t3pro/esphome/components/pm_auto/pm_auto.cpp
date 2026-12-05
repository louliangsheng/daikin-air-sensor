#include "pm_auto.h"
#include "esphome/core/log.h"

namespace esphome::pm_auto {

static const char *const TAG = "pm_auto";

void PM25Auto::update() {
  uint8_t frame[12]{};
  if (this->read(frame, sizeof(frame)) != i2c::ERROR_OK) {
    this->detector_.read_failed();
    this->status_set_warning();
    return;
  }
  this->status_clear_warning();

  const bool identifying = this->detector_.layout() == FrameLayout::UNKNOWN;
  uint16_t pm25 = 0;
  if (!this->detector_.read(frame, pm25)) {
    if (identifying)
      ESP_LOGD(TAG, "检测 PM 模组，状态候选 0x%02X / 0x%02X", frame[3], frame[2]);
    return;
  }
  if (identifying)
    ESP_LOGI(TAG, "识别到 %s", this->detector_.layout() == FrameLayout::PM2005 ? "PM2005" : "PM2105");
  this->pm25_sensor_->publish_state(pm25);
}

}  // namespace esphome::pm_auto
