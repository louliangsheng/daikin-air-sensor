#pragma once

#include <cstdint>

namespace esphome::pm_auto {

enum class FrameLayout : uint8_t { UNKNOWN, PM2005, PM2105 };

inline uint16_t read_pm(const uint8_t *data) {
  return (static_cast<uint16_t>(data[0]) << 8) | data[1];
}

inline bool read_measurement(const uint8_t (&frame)[12], FrameLayout layout, uint16_t &pm25) {
  // Offsets match ESPHome's PM2005/PM2105 component.
  const uint8_t status = layout == FrameLayout::PM2005 ? 3 : 2;
  if (frame[status - 2] != 0x16 || frame[status] != 0x80)
    return false;

  const uint16_t pm1 = read_pm(frame + status + 1);
  const uint16_t pm2_5 = read_pm(frame + status + 3);
  const uint16_t pm10 = read_pm(frame + status + 5);
  // The three concentrations are cumulative size ranges.
  if (pm1 > pm2_5 || pm2_5 > pm10)
    return false;
  pm25 = pm2_5;
  return true;
}

class FrameDetector {
 public:
  FrameLayout layout() const { return this->layout_; }

  bool read(const uint8_t (&frame)[12], uint16_t &pm25) {
    if (this->layout_ != FrameLayout::UNKNOWN)
      return read_measurement(frame, this->layout_, pm25);

    uint16_t pm2005 = 0;
    uint16_t pm2105 = 0;
    const bool valid_2005 = read_measurement(frame, FrameLayout::PM2005, pm2005);
    const bool valid_2105 = read_measurement(frame, FrameLayout::PM2105, pm2105);
    if (valid_2005 == valid_2105) {
      this->candidate_ = FrameLayout::UNKNOWN;
      return false;
    }

    const FrameLayout observed = valid_2005 ? FrameLayout::PM2005 : FrameLayout::PM2105;
    if (this->candidate_ != observed) {
      this->candidate_ = observed;
      return false;
    }
    this->layout_ = observed;
    pm25 = valid_2005 ? pm2005 : pm2105;
    return true;
  }

  void read_failed() { this->candidate_ = FrameLayout::UNKNOWN; }

 private:
  FrameLayout candidate_{FrameLayout::UNKNOWN};
  FrameLayout layout_{FrameLayout::UNKNOWN};
};

}  // namespace esphome::pm_auto
