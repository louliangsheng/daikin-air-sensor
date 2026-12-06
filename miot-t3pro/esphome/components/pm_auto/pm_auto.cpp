#include "pm_auto.h"
#include <cmath>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::pm_auto {

static const char *const TAG = "pm_auto";
static constexpr uint32_t CONTINUOUS_READ_MS = 15000;
// The Daikin community driver allows 36 s for a fresh dynamic result in a 59 s wake window.
static constexpr uint32_t WAKE_WARMUP_MS = 36000;
static constexpr uint32_t WAKE_TIMEOUT_MS = 59000;

void PM25Auto::set_interval_minutes(float minutes) {
  if (!(minutes >= 0.0f && minutes <= 60.0f))
    return;
  const uint32_t interval = static_cast<uint32_t>(std::lround(minutes)) * 60000U;
  if ((this->interval_ms_ == 0) != (interval == 0))
    this->has_cycle_ = false;
  this->interval_ms_ = interval;
}

bool PM25Auto::set_mode_(Mode mode, uint16_t parameter) {
  const uint8_t command = static_cast<uint8_t>(mode);
  const uint8_t high = static_cast<uint8_t>(parameter >> 8);
  const uint8_t low = static_cast<uint8_t>(parameter);
  const uint8_t checksum = 0x16 ^ 0x07 ^ command ^ high ^ low;
  const uint8_t packet[] = {0x16, 0x07, command, high, low, 0, checksum};
  if (this->write(packet, sizeof(packet)) != i2c::ERROR_OK) {
    this->status_set_warning();
    return false;
  }
  this->mode_ = mode;
  ESP_LOGD(TAG, "PM measurement command 0x%02X acknowledged", command);
  return true;
}

bool PM25Auto::read_sample_(uint16_t &pm25) {
  uint8_t frame[12]{};
  if (this->read(frame, sizeof(frame)) != i2c::ERROR_OK) {
    this->detector_.read_failed();
    this->status_set_warning();
    return false;
  }

  // A measuring frame after the wake command distinguishes a new cycle from cached results.
  const auto layout = this->detector_.layout();
  if ((layout != FrameLayout::PM2005 && frame[0] == 0x16 && frame[2] == 3) ||
      (layout != FrameLayout::PM2105 && frame[1] == 0x16 && frame[3] == 3))
    this->saw_measuring_ = true;
  const bool identifying = this->detector_.layout() == FrameLayout::UNKNOWN;
  if (!this->detector_.read(frame, pm25))
    return false;
  if (identifying)
    ESP_LOGI(TAG, "Detected %s", this->detector_.layout() == FrameLayout::PM2005 ? "PM2005" : "PM2105");
  return true;
}

void PM25Auto::update_continuous_(uint32_t now) {
  if (this->mode_ != Mode::CONTINUOUS) {
    if (this->set_mode_(Mode::CONTINUOUS, UINT16_MAX))
      this->last_continuous_read_ms_ = now;
    return;
  }
  if (now - this->last_continuous_read_ms_ < CONTINUOUS_READ_MS)
    return;
  this->last_continuous_read_ms_ = now;
  uint16_t pm25 = 0;
  if (this->read_sample_(pm25)) {
    this->status_clear_warning();
    this->pm25_sensor_->publish_state(pm25);
  }
}

void PM25Auto::update_periodic_(uint32_t now) {
  if (!this->has_cycle_ || (this->mode_ == Mode::CLOSED && now - this->cycle_started_ms_ >= this->interval_ms_)) {
    if (this->set_mode_(Mode::DYNAMIC)) {
      this->has_cycle_ = true;
      this->cycle_started_ms_ = now;
      this->saw_measuring_ = false;
      this->sample_published_ = false;
      this->detector_.read_failed();
    }
    return;
  }
  if (this->mode_ != Mode::DYNAMIC)
    return;
  const uint32_t elapsed = now - this->cycle_started_ms_;
  if (this->sample_published_ || elapsed >= WAKE_TIMEOUT_MS) {
    if (!this->sample_published_) {
      this->status_set_warning();
      ESP_LOGD(TAG, "PM2.5 sampling timed out");
    }
    this->set_mode_(Mode::CLOSED);
    return;
  }
  uint16_t pm25 = 0;
  if (!this->read_sample_(pm25) || !this->saw_measuring_ || elapsed < WAKE_WARMUP_MS)
    return;
  this->status_clear_warning();
  this->sample_published_ = true;
  this->pm25_sensor_->publish_state(pm25);
  if (this->interval_ms_ != 0)
    this->set_mode_(Mode::CLOSED);
}

void PM25Auto::update() {
  const uint32_t now = millis();
  if (this->interval_ms_ == 0)
    this->update_continuous_(now);
  else
    this->update_periodic_(now);
}

}  // namespace esphome::pm_auto
