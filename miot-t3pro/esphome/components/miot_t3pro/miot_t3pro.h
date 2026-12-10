#pragma once

#include "esphome/core/component.h"
#include "esphome/components/esp32_ble_server/ble_characteristic.h"

#include "miot_auth.h"
#include "miot_device.h"
#include "miot_beacon.h"
#include "miot_profiles.h"

namespace esphome {
namespace miot_t3pro {

class MiotT3Pro : public Component {
 public:
  void setup() override;
  void loop() override;
  float get_setup_priority() const override { return setup_priority::AFTER_BLUETOOTH; }

  void set_report_interval(uint32_t ms) { this->report_interval_ms_ = ms; }
  // 广播轮发间隔，运行时可调。
  void set_adv_min_gap(uint32_t ms) {
    this->adv_min_gap_ms_ = ms < 3000 ? 3000 : (ms > 300000 ? 300000 : ms);
  }

  // YAML 入口
  void set_identity_mac();
  void set_characteristics(esp32_ble_server::BLECharacteristic *c10,
                           esp32_ble_server::BLECharacteristic *c19,
                           esp32_ble_server::BLECharacteristic *c1a,
                           esp32_ble_server::BLECharacteristic *c1b);
  void set_info_characteristics(esp32_ble_server::BLECharacteristic *c02,
                                esp32_ble_server::BLECharacteristic *c04,
                                esp32_ble_server::BLECharacteristic *c13,
                                esp32_ble_server::BLECharacteristic *c14,
                                esp32_ble_server::BLECharacteristic *c16,
                                esp32_ble_server::BLECharacteristic *c17,
                                esp32_ble_server::BLECharacteristic *c18);
  void on_connect(uint16_t conn_id);
  void on_disconnect(uint16_t conn_id);
  void gatts_event_handler(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if,
                           esp_ble_gatts_cb_param_t *param);
  void on_gatt_write(uint16_t chr, const std::vector<uint8_t> &data);

  void set_temperature(float v);
  void set_humidity(float v);
  void set_co2(float v);
  void trigger_wake(uint32_t duration_ms = 120000);
  void unbind_live();

 protected:
  int build_frame_(uint8_t slot);
  void apply_adv_();
  void push_all_props_(uint32_t now);
  int notify_char_(esp32_ble_server::BLECharacteristic *c, const uint8_t *d, size_t len);

  static void port_log_(void *user, int level, const char *tag, const char *fmt, ...);
  static uint32_t port_time_now_(void *user);
  static int port_random_(void *user, uint8_t *out, size_t len);
  static int notify_spec_(void *user, const uint8_t *d, size_t len);
  static int notify_0010_(void *user, const uint8_t *d, size_t len);
  static int notify_0019_(void *user, const uint8_t *d, size_t len);
  static void id_save_(void *user, const miot_auth_identity_t *id);
  static bool id_load_(void *user, miot_auth_identity_t *id);
  static bool spec_get_(void *user, uint8_t siid, uint16_t piid, miot_spec_value_t *out);

  int pick_adv_slot_(uint32_t now);
  bool adv_slot_valid_(int i) const;
  bool reserve_fcnt_();
  bool is_auth_cmd_(const uint8_t *d, size_t len) const;

  uint8_t mac_air_[6] = {0};
  uint8_t frame_[32] = {0};
  uint8_t frame_len_ = 0;
  uint8_t adv_idx_ = 0;
  uint8_t hello_fcnt_ = 1;
  uint32_t next_fcnt_ = 0;
  uint32_t fcnt_reserved_until_ = 0;
  uint8_t v_hum_ = 0;
  uint16_t v_co2_ = 0;
  uint8_t v_batt_ = 100;
  float v_temp_ = NAN;

  miot_auth_t auth_{};
  miot_device_t dev_{};
  miot_port_t port_{};
  miot_auth_port_t auth_port_{};

  esp32_ble_server::BLECharacteristic *c10_{nullptr};
  esp32_ble_server::BLECharacteristic *c19_{nullptr};
  esp32_ble_server::BLECharacteristic *c1a_{nullptr};
  esp32_ble_server::BLECharacteristic *c1b_{nullptr};
  esp32_ble_server::BLECharacteristic *c13_{nullptr};
  esp32_ble_server::BLECharacteristic *c14_{nullptr};
  esp32_ble_server::BLECharacteristic *spec_rx_char_{nullptr};

  uint16_t last_added_uuid16_{0};
  uint16_t c10_cccd_handle_{0};
  uint16_t c19_cccd_handle_{0};
  uint16_t c1a_cccd_handle_{0};
  uint16_t c1b_cccd_handle_{0};
  bool c10_sub_{false};
  bool c19_sub_{false};
  bool c1a_sub_{false};
  bool c1b_sub_{false};

  esp32_ble_server::BLECharacteristic *pick_spec_char_() const;
  bool is_char_subscribed_(const esp32_ble_server::BLECharacteristic *c) const;

  bool connected_{false};
  uint16_t conn_id_{0xFFFF};
  uint16_t att_mtu_{23};
  uint32_t last_inbound_ms_{0};
  uint32_t last_adv_ms_{0};
  // 按属性分槽上报：0=温度 1=湿度 2=CO2 3=电量
  uint32_t adv_last_ms_[4]{0, 0, 0, 0};
  bool has_humidity_{false};
  bool has_co2_{false};
  uint32_t batt_push_ms_{0};
  uint32_t last_props_ms_{0};
  uint32_t login_ms_{0};
  uint8_t login_push_count_{0};
  bool version_sent_{false};
  uint32_t last_status_ms_{0};
  uint32_t report_interval_ms_{15000};
  uint32_t adv_min_gap_ms_{15000};
  uint32_t wake_started_ms_{0};
  uint32_t wake_duration_ms_{120000};
  bool wake_active_{false};
  bool was_bound_{false};
  bool was_logged_in_{false};
};

}  // namespace miot_t3pro
}  // namespace esphome
