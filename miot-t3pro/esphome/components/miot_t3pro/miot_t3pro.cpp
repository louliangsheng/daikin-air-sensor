#include "miot_t3pro.h"

extern "C" void miot_port_esp32_crypto_init(void);

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "esphome/core/log.h"
#include "esphome/components/esp32_ble/ble.h"
#include "esphome/components/esp32_ble_server/ble_server.h"

#include "esp_bt.h"
#include "esp_gatt_common_api.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

namespace esphome {
namespace miot_t3pro {

static const char *const TAG = "miot_t3pro";
static constexpr uint16_t MIOT_PID = 0x9AB9;
static const char *const MIOT_NAME = "MJWSD07MMC";
static const char *const NVS_NS = "t3pro";
static const char *const NVS_FCNT_LIMIT = "fcnt_limit";
static constexpr uint32_t FCNT_BLOCK_SIZE = 256;
static constexpr uint32_t IDLE_CLOSE_MS = 30000;
static constexpr uint32_t AUTH_IDLE_CLOSE_MS = 60000;
static constexpr uint32_t ADV_BATT_MS = 21600000;       // 6 h

// ---------------------------------------------------------------------------
void MiotT3Pro::setup() {
  uint8_t mac[6] = {0};
  esp_read_mac(mac, ESP_MAC_BT);
  for (int i = 0; i < 6; i++)
    this->mac_air_[i] = mac[5 - i];
  ESP_LOGI(TAG, "BLE MAC in over-the-air byte order %02X:%02X:%02X:%02X:%02X:%02X",
           this->mac_air_[0], this->mac_air_[1], this->mac_air_[2],
           this->mac_air_[3], this->mac_air_[4], this->mac_air_[5]);

  this->v_batt_ = 100;  // 无电池 ADC，固定 100%

  this->port_.send_notify = &MiotT3Pro::notify_spec_;
  this->port_.time_now = &MiotT3Pro::port_time_now_;
  this->port_.random = &MiotT3Pro::port_random_;
  this->port_.log = &MiotT3Pro::port_log_;
  this->port_.user = this;

  this->auth_port_.notify_0010 = &MiotT3Pro::notify_0010_;
  this->auth_port_.notify_0019 = &MiotT3Pro::notify_0019_;
  this->auth_port_.save = &MiotT3Pro::id_save_;
  this->auth_port_.load = &MiotT3Pro::id_load_;
  this->auth_port_.random = &MiotT3Pro::port_random_;
  this->auth_port_.user = this;

  miot_prop_t *tbl = nullptr;
  size_t cnt = 0;
  t3pro_init(&this->dev_, &this->port_, &tbl, &cnt);
  // 改由 MiotT3Pro::spec_get_ 动态响应 GET，避免传感器未就绪时返回静态假值或 0
  miot_device_attach(&this->dev_, nullptr, 0, &MiotT3Pro::spec_get_, nullptr, this);
  ESP_LOGI(TAG, "MIoT spec table has %u entries (7.1001 / 7.1002 / 8.1029 / 4.1003)", (unsigned) cnt);

  miot_port_esp32_crypto_init();
  miot_auth_init(&this->auth_, &this->auth_port_);
  this->auth_.id.pid = MIOT_PID;
  memcpy(this->auth_.id.mac, this->mac_air_, 6);
  uint32_t t0 = millis();
  miot_auth_prepare(&this->auth_);
  ESP_LOGI(TAG, "ECDH preparation took %lu ms", (unsigned long) (millis() - t0));

  if (esp32_ble::global_ble != nullptr) {
    auto fe95 = esp32_ble::ESPBTUUID::from_uint16(0xFE95);
    esp32_ble::global_ble->advertising_add_service_uuid(fe95);
    esp32_ble::global_ble->advertising_set_priority_uuid(fe95);
  }
  this->adv_idx_ = this->auth_.bound ? 3 : 0;
  this->build_frame_(this->adv_idx_);
  this->apply_adv_();
  this->last_adv_ms_ = millis();
  this->last_props_ms_ = millis();
  this->batt_push_ms_ = millis();
  for (int i = 0; i < 4; i++)
    this->adv_last_ms_[i] = millis();
  this->was_bound_ = this->auth_.bound != 0;

  ESP_LOGI(TAG, "3 Pro identity %s / 0x%04X, spec reporting interval %lu ms, advertising interval %lu ms",
           MIOT_NAME, MIOT_PID, (unsigned long) this->report_interval_ms_,
           (unsigned long) this->adv_min_gap_ms_);
}

void MiotT3Pro::set_identity_mac() {
  ESP_LOGI(TAG, "Using the factory BLE MAC address");
}

void MiotT3Pro::set_characteristics(esp32_ble_server::BLECharacteristic *c10,
                                    esp32_ble_server::BLECharacteristic *c19,
                                    esp32_ble_server::BLECharacteristic *c1a,
                                    esp32_ble_server::BLECharacteristic *c1b) {
  this->c10_ = c10;
  this->c19_ = c19;
  this->c1a_ = c1a;
  this->c1b_ = c1b;
  ESP_LOGI(TAG, "GATT characteristics %p %p %p %p", (void *) c10, (void *) c19, (void *) c1a,
           (void *) c1b);
}

void MiotT3Pro::set_info_characteristics(esp32_ble_server::BLECharacteristic *c02,
                                         esp32_ble_server::BLECharacteristic *c04,
                                         esp32_ble_server::BLECharacteristic *c13,
                                         esp32_ble_server::BLECharacteristic *c14,
                                         esp32_ble_server::BLECharacteristic *c16,
                                         esp32_ble_server::BLECharacteristic *c17,
                                         esp32_ble_server::BLECharacteristic *c18) {
  this->c13_ = c13;
  this->c14_ = c14;
  if (c02 != nullptr) {
    const uint8_t pid_le[2] = {static_cast<uint8_t>(MIOT_PID & 0xFF), static_cast<uint8_t>(MIOT_PID >> 8)};
    c02->set_value(pid_le, sizeof(pid_le));
  }
  if (c04 != nullptr) {
    c04->set_value("9.9.9_9999");
  }
  if (c13 != nullptr) {
    c13->on_read([this](uint16_t) {
      size_t off = 0;
      size_t end = sizeof(this->auth_.id.did);
      while (off < end && this->auth_.id.did[off] == 0x00)
        off++;
      while (end > off && this->auth_.id.did[end - 1] == 0x00)
        end--;
      const size_t n = end - off;
      if (n > 0) {
        this->c13_->set_value(this->auth_.id.did + off, n);
      } else {
        static const uint8_t zero20[20] = {0};
        this->c13_->set_value(zero20, sizeof(zero20));
      }
      ESP_LOGD(TAG, "GATT read 0013 did_len=%u", (unsigned) n);
    });
  }
  if (c14 != nullptr) {
    c14->on_read([this](uint16_t) {
      if (this->auth_.bound) {
        this->c14_->set_value(this->auth_.id.bind_key, sizeof(this->auth_.id.bind_key));
      } else {
        static const uint8_t zero16[16] = {0};
        this->c14_->set_value(zero16, sizeof(zero16));
      }
      ESP_LOGD(TAG, "GATT read 0014 beacon_key bound=%d", this->auth_.bound);
    });
  }
  const uint8_t zero = 0;
  if (c16 != nullptr) c16->set_value(&zero, 1);
  if (c17 != nullptr) c17->set_value(&zero, 1);
  if (c18 != nullptr) c18->set_value(&zero, 1);
}

// ---------------------------------------------------------------------------
// 广播
// ---------------------------------------------------------------------------
int MiotT3Pro::build_frame_(uint8_t slot) {
  miot_beacon_cfg_t cfg{};
  cfg.pid = MIOT_PID;
  memcpy(cfg.mac_air, this->mac_air_, 6);

  if (this->auth_.bound == 0) {
    int fl = miot_beacon_frame_hello(&cfg, this->hello_fcnt_++, 2, this->frame_, sizeof(this->frame_));
    if (fl < 0) {
      ESP_LOGE(TAG, "Could not build the discovery frame, rc=%d", fl);
      this->frame_len_ = 0;
      return fl;
    }
    this->frame_[1] = 0x2A;  // 未绑定：可被连接
    this->frame_len_ = (uint8_t) fl;
    ESP_LOGD(TAG, "Unbound discovery frame, %u bytes", this->frame_len_);
    return fl;
  }

  memcpy(cfg.beacon_key, this->auth_.id.bind_key, 16);

  uint8_t objs[16];
  size_t n = 0;
  switch (slot) {
    case 0:
      n = miot_beacon_obj_f32(objs, MB_OBJ_TEMP_F32_5C, this->v_temp_);
      break;
    case 1:
      n = miot_beacon_obj_u8(objs, MB_OBJ_HUM_U8_5C, this->v_hum_);
      break;
    case 2:
      n = miot_beacon_obj_u16(objs, MB_OBJ_CO2_U16, this->v_co2_);
      break;
    default:
      n = miot_beacon_obj_u8(objs, MB_OBJ_BATT_U8_50, this->v_batt_);
      break;
  }

  if (this->next_fcnt_ == this->fcnt_reserved_until_ && !this->reserve_fcnt_()) {
    this->frame_len_ = 0;
    return -1;
  }
  const uint32_t counter = this->next_fcnt_++;
  int fl = miot_beacon_frame_v5_nomac(&cfg, counter, objs, n, this->frame_,
                                      sizeof(this->frame_));
  if (fl < 0) {
    ESP_LOGE(TAG, "Could not build the encrypted frame, rc=%d", fl);
    this->frame_len_ = 0;
    return fl;
  }
  if (this->wake_active_)
    this->frame_[1] = 0x5B;  // 唤醒窗口：bit9 solicited=1，便于米家 App 蓝牙直连
  this->frame_len_ = (uint8_t) fl;
  ESP_LOGD(TAG, "Advertising frame slot=%u length=%u bytes fcnt=%lu", slot, this->frame_len_,
           (unsigned long) counter);
  return fl;
}

bool MiotT3Pro::adv_slot_valid_(int i) const {
  switch (i) {
    case 0: return !std::isnan(this->v_temp_);
    case 1: return this->has_humidity_;
    case 2: return this->has_co2_;
    default: return true;
  }
}

int MiotT3Pro::pick_adv_slot_(uint32_t now) {
  int slot = -1;
  uint32_t oldest = 0;
  for (int i = 0; i < 4; i++) {
    if (!this->adv_slot_valid_(i))
      continue;
    const uint32_t age = now - this->adv_last_ms_[i];
    if (i == 3 && age < ADV_BATT_MS)
      continue;
    if (slot < 0 || age > oldest) {
      slot = i;
      oldest = age;
    }
  }
  return slot;
}

void MiotT3Pro::apply_adv_() {
  if (this->frame_len_ == 0 || esp32_ble::global_ble == nullptr)
    return;

  std::vector<uint8_t> sd;
  sd.reserve(this->frame_len_ + 2);
  sd.push_back(0x95);
  sd.push_back(0xFE);
  sd.insert(sd.end(), this->frame_, this->frame_ + this->frame_len_);
  esp32_ble::global_ble->advertising_set_service_data_and_name(sd, false);

  uint8_t mfr[14];
  size_t m = 0;
  mfr[m++] = 0x8F;
  mfr[m++] = 0x03;
  mfr[m++] = 0x30;
  mfr[m++] = (uint8_t) (this->auth_.bound ? 0x00 : 0x20);
  mfr[m++] = (uint8_t) (MIOT_PID & 0xFF);
  mfr[m++] = (uint8_t) (MIOT_PID >> 8);
  mfr[m++] = this->frame_[4];
  for (int i = 0; i < 6; i++)
    mfr[m++] = this->mac_air_[i];
  mfr[m++] = 0x08;
  esp32_ble::global_ble->advertising_set_manufacturer_data(
      std::vector<uint8_t>(mfr, mfr + m));
}

// ---------------------------------------------------------------------------
void MiotT3Pro::loop() {
  uint32_t now = millis();
  miot_auth_poll(&this->auth_, now);

  const uint32_t idle_limit = this->auth_.logged_in ? IDLE_CLOSE_MS : AUTH_IDLE_CLOSE_MS;
  if (this->connected_ && this->conn_id_ != 0xFFFF &&
      now - this->last_inbound_ms_ >= idle_limit) {
    ESP_LOGW(TAG, "Disconnecting idle connection %u after %u s to resume advertising", this->conn_id_,
             (unsigned) (idle_limit / 1000));
    if (esp32_ble_server::global_ble_server != nullptr)
      esp_ble_gatts_close(esp32_ble_server::global_ble_server->get_gatts_if(),
                          this->conn_id_);
    this->last_inbound_ms_ = now;
  }

  if (this->wake_active_ && (now - this->wake_started_ms_ >= this->wake_duration_ms_)) {
    this->wake_active_ = false;
    ESP_LOGI(TAG, "Wake window closed, returning to normal advertising");
    if (!this->connected_ && this->auth_.bound != 0) {
      this->last_adv_ms_ = now;
      if (this->build_frame_(this->adv_idx_) >= 0)
        this->apply_adv_();
    }
  }

  if (this->last_status_ms_ == 0 || now - this->last_status_ms_ >= 10000) {
    this->last_status_ms_ = now;
    ESP_LOGI(TAG,
             "Status bound=%d login=%d conn=%d wake=%d next_fcnt=%lu fc=%02X%02X "
             "mac=%02X:%02X:%02X:%02X:%02X:%02X",
             this->auth_.bound, this->auth_.logged_in, this->connected_, this->wake_active_ ? 1 : 0,
             (unsigned long) this->next_fcnt_, this->frame_[0],
             this->frame_[1], this->mac_air_[0], this->mac_air_[1], this->mac_air_[2],
             this->mac_air_[3], this->mac_air_[4], this->mac_air_[5]);
  }

  if (this->auth_.bound != this->was_bound_) {
    this->was_bound_ = this->auth_.bound != 0;
    ESP_LOGI(TAG, "*** %s ***", this->was_bound_ ? "Binding succeeded, starting encrypted advertising" : "Binding cleared");
    if (this->was_bound_)
      this->adv_idx_ = this->adv_slot_valid_(0) ? 0 : 3;
    this->build_frame_(this->adv_idx_);
    if (!this->connected_)
      this->apply_adv_();
  }

  if (this->auth_.logged_in != 0 && !this->was_logged_in_) {
    this->was_logged_in_ = true;
    miot_device_set_session_keys(&this->dev_, miot_auth_session_keys(&this->auth_));
    this->login_ms_ = now;
    this->login_push_count_ = 0;
    this->version_sent_ = false;
    ESP_LOGI(TAG, "MIoT spec session established (sub 10=%d 19=%d 1A=%d 1B=%d)",
             this->c10_sub_ ? 1 : 0, this->c19_sub_ ? 1 : 0,
             this->c1a_sub_ ? 1 : 0, this->c1b_sub_ ? 1 : 0);
  } else if (this->auth_.logged_in == 0) {
    this->was_logged_in_ = false;
    this->version_sent_ = false;
  }

  if (this->auth_.logged_in != 0 && this->connected_) {
    if (!this->version_sent_ && now - this->login_ms_ >= 150) {
      this->version_sent_ = true;
      miot_device_send_version_reply(&this->dev_, this->dev_.tid++);
    }
    if (this->login_push_count_ < 3) {
      uint32_t wait = this->login_push_count_ == 0 ? 400 : (this->login_push_count_ == 1 ? 1500 : 3000);
      if (now - this->login_ms_ >= wait) {
        this->push_all_props_(now);
        this->login_push_count_++;
      }
    } else if (now - this->last_props_ms_ >= this->report_interval_ms_) {
      this->last_props_ms_ = now;
      this->push_all_props_(now);
    }
  }

  if (!this->connected_ && this->auth_.bound == 0) {
    // 未绑定：只更新供 App 发现的 hello 帧。
    if (now - this->last_adv_ms_ >= 15000) {
      this->last_adv_ms_ = now;
      if (this->build_frame_(0) >= 0)
        this->apply_adv_();
    }
  } else if (!this->connected_ && now - this->last_adv_ms_ >= this->adv_min_gap_ms_) {
    const int slot = this->pick_adv_slot_(now);
    if (slot < 0)
      return;
    this->last_adv_ms_ = now;
    if (this->build_frame_((uint8_t) slot) >= 0) {
      this->adv_last_ms_[slot] = now;
      this->adv_idx_ = (uint8_t) slot;
      this->apply_adv_();
      ESP_LOGI(TAG, "Reporting slot=%u fcnt=%lu", slot, (unsigned long) (this->next_fcnt_ - 1));
    }
  }
}

// ---------------------------------------------------------------------------
// GATT
// ---------------------------------------------------------------------------
bool MiotT3Pro::is_auth_cmd_(const uint8_t *d, size_t len) const {
  if (len == 1 && d[0] == 0xA4)
    return true;
  if (len != 4)
    return false;
  if (d[1] || d[2] || d[3])
    return false;
  return d[0] == 0x24 || d[0] == 0x13 || (d[0] & 0x7F) == 0x22;
}

void MiotT3Pro::on_gatt_write(uint16_t chr, const std::vector<uint8_t> &data) {
  if (data.empty())
    return;
  this->connected_ = true;
  this->last_inbound_ms_ = millis();
  const bool auth_cmd = chr == 0x0010 && this->is_auth_cmd_(data.data(), data.size());
  ESP_LOGI(TAG, "GATT RX chr=%04X len=%u state=%d", chr, (unsigned) data.size(), this->auth_.state);
  if (auth_cmd)
    ESP_LOGI(TAG, "Authentication command 0x%02X", data[0]);
  else if (chr == 0x0010 && data.size() == 4 && data[0] == 0x13 &&
           data[1] == 0 && data[2] == 0 && data[3] == 0)
    ESP_LOGI(TAG, "Binding confirmation (0x13) written to 0x0010, state=%d", this->auth_.state);
  switch (chr) {
    case 0x0013:
      if (data.size() >= 4 && data.size() <= sizeof(this->auth_.id.did))
        miot_auth_set_did(&this->auth_, data.data(), data.size());
      break;
    case 0x0010:
      if (auth_cmd) {
        miot_auth_on_0010(&this->auth_, data.data(), data.size());
      } else {
        this->spec_rx_char_ = this->c10_;
        miot_device_on_rx(&this->dev_, data.data(), data.size());
      }
      break;
    case 0x0019:
      if (!this->auth_.logged_in) {
        miot_auth_on_0019(&this->auth_, data.data(), data.size());
      } else {
        this->spec_rx_char_ = this->c19_;
        miot_device_on_rx(&this->dev_, data.data(), data.size());
      }
      break;
    case 0x001A:
      if (!this->auth_.logged_in) {
        miot_auth_on_0019(&this->auth_, data.data(), data.size());
      } else {
        this->spec_rx_char_ = this->c1a_;
        miot_device_on_rx(&this->dev_, data.data(), data.size());
      }
      break;
    case 0x001B:
      if (!this->auth_.logged_in) {
        miot_auth_on_0019(&this->auth_, data.data(), data.size());
      } else {
        this->spec_rx_char_ = this->c1b_;
        miot_device_on_rx(&this->dev_, data.data(), data.size());
      }
      break;
    default:
      break;
  }
}

void MiotT3Pro::on_connect(uint16_t conn_id) {
  ESP_LOGI(TAG, "Phone connected, conn=%u", conn_id);
  this->connected_ = true;
  this->conn_id_ = conn_id;
  this->att_mtu_ = 23;
  this->spec_rx_char_ = nullptr;
  this->c10_sub_ = false;
  this->c19_sub_ = false;
  this->c1a_sub_ = false;
  this->c1b_sub_ = false;
  this->last_inbound_ms_ = millis();
}

void MiotT3Pro::on_disconnect(uint16_t conn_id) {
  ESP_LOGI(TAG, "Phone disconnected, conn=%u", conn_id);
  miot_auth_on_disconnect(&this->auth_);
  miot_device_session_reset(&this->dev_);
  this->connected_ = false;
  this->conn_id_ = 0xFFFF;
  this->spec_rx_char_ = nullptr;
  this->c10_sub_ = false;
  this->c19_sub_ = false;
  this->c1a_sub_ = false;
  this->c1b_sub_ = false;
  this->was_logged_in_ = false;
  this->build_frame_(this->adv_idx_);
  this->apply_adv_();
}

void MiotT3Pro::gatts_event_handler(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if,
                                    esp_ble_gatts_cb_param_t *param) {
  (void) gatts_if;
  switch (event) {
    case ESP_GATTS_REG_EVT: {
      if (param->reg.status == ESP_GATT_OK && param->reg.app_id == 0) {
        // ESPHome enables Bluedroid in its loop, after component setup.
        const esp_err_t err = esp_ble_gatt_set_local_mtu(247);
        if (err == ESP_OK)
          ESP_LOGD(TAG, "Local ATT MTU set to 247");
        else
          ESP_LOGW(TAG, "Could not set the local ATT MTU to 247 (%s)", esp_err_to_name(err));
      }
      break;
    }
    case ESP_GATTS_ADD_CHAR_EVT:
      if (param->add_char.status == ESP_GATT_OK &&
          param->add_char.char_uuid.len == ESP_UUID_LEN_16) {
        this->last_added_uuid16_ = param->add_char.char_uuid.uuid.uuid16;
      } else {
        this->last_added_uuid16_ = 0;
      }
      break;
    case ESP_GATTS_MTU_EVT:
      if (param->mtu.conn_id == this->conn_id_) {
        this->att_mtu_ = param->mtu.mtu;
        ESP_LOGI(TAG, "GATT MTU conn=%u mtu=%u", this->conn_id_, this->att_mtu_);
      }
      break;
    case ESP_GATTS_ADD_CHAR_DESCR_EVT:
      if (param->add_char_descr.status == ESP_GATT_OK &&
          param->add_char_descr.descr_uuid.len == ESP_UUID_LEN_16 &&
          param->add_char_descr.descr_uuid.uuid.uuid16 == ESP_GATT_UUID_CHAR_CLIENT_CONFIG) {
        const uint16_t h = param->add_char_descr.attr_handle;
        if (this->last_added_uuid16_ == 0x0010) this->c10_cccd_handle_ = h;
        else if (this->last_added_uuid16_ == 0x0019) this->c19_cccd_handle_ = h;
        else if (this->last_added_uuid16_ == 0x001A) this->c1a_cccd_handle_ = h;
        else if (this->last_added_uuid16_ == 0x001B) this->c1b_cccd_handle_ = h;
        ESP_LOGD(TAG, "GATT CCCD uuid=0x%04X handle=0x%04X", this->last_added_uuid16_, h);
      }
      break;
    case ESP_GATTS_WRITE_EVT:
      if (param->write.conn_id == this->conn_id_) {
        if (param->write.len == 2 && param->write.value != nullptr && param->write.handle != 0) {
          const bool en = (param->write.value[0] & 0x03) != 0;
          if (param->write.handle == this->c10_cccd_handle_) {
            this->c10_sub_ = en;
            ESP_LOGI(TAG, "GATT subscribe uuid=0x0010 en=%d", en ? 1 : 0);
          } else if (param->write.handle == this->c19_cccd_handle_) {
            this->c19_sub_ = en;
            ESP_LOGI(TAG, "GATT subscribe uuid=0x0019 en=%d", en ? 1 : 0);
          } else if (param->write.handle == this->c1a_cccd_handle_) {
            this->c1a_sub_ = en;
            ESP_LOGI(TAG, "GATT subscribe uuid=0x001A en=%d", en ? 1 : 0);
          } else if (param->write.handle == this->c1b_cccd_handle_) {
            this->c1b_sub_ = en;
            ESP_LOGI(TAG, "GATT subscribe uuid=0x001B en=%d", en ? 1 : 0);
          }
        }
        ESP_LOGD(TAG, "GATT write conn=%u handle=0x%04X len=%u", this->conn_id_, param->write.handle,
                 param->write.len);
      }
      break;
    case ESP_GATTS_CONGEST_EVT:
      ESP_LOGW(TAG, "GATT congestion conn=%u active=%d", param->congest.conn_id, param->congest.congested);
      break;
    case ESP_GATTS_CONF_EVT:
      if (param->conf.status != ESP_GATT_OK)
        ESP_LOGW(TAG, "GATT send failed conn=%u handle=0x%04X status=0x%02X",
                 param->conf.conn_id, param->conf.handle, param->conf.status);
      break;
    case ESP_GATTS_DISCONNECT_EVT:
      ESP_LOGI(TAG, "GATT disconnect conn=%u reason=0x%02X", param->disconnect.conn_id,
               param->disconnect.reason);
      break;
    default:
      break;
  }
}

// ---------------------------------------------------------------------------
// 上报
// ---------------------------------------------------------------------------
bool MiotT3Pro::spec_get_(void *user, uint8_t siid, uint16_t piid, miot_spec_value_t *out) {
  auto *self = static_cast<MiotT3Pro *>(user);
  if (siid == 7 && piid == 1001 && !std::isnan(self->v_temp_)) {
    out->type = MIOT_TYPE_FLOAT;
    out->val.f = self->v_temp_;
    return true;
  }
  if (siid == 7 && piid == 1002 && self->has_humidity_) {
    out->type = MIOT_TYPE_U8;
    out->val.u8 = self->v_hum_;
    return true;
  }
  if (siid == 8 && piid == 1029 && self->has_co2_) {
    out->type = MIOT_TYPE_U16;
    out->val.u16 = self->v_co2_;
    return true;
  }
  if (siid == 4 && piid == 1003) {
    out->type = MIOT_TYPE_U8;
    out->val.u8 = self->v_batt_;
    return true;
  }
  return false;
}

void MiotT3Pro::push_all_props_(uint32_t now) {
  miot_spec_value_t pc[4]{};
  size_t cnt = 0;
  if (!std::isnan(this->v_temp_)) {
    pc[cnt].siid = 7;
    pc[cnt].piid = 1001;
    pc[cnt].type = MIOT_TYPE_FLOAT;
    pc[cnt].val.f = this->v_temp_;
    cnt++;
  }
  if (this->has_humidity_) {
    pc[cnt].siid = 7;
    pc[cnt].piid = 1002;
    pc[cnt].type = MIOT_TYPE_U8;
    pc[cnt].val.u8 = this->v_hum_;
    cnt++;
  }
  if (this->has_co2_) {
    pc[cnt].siid = 8;
    pc[cnt].piid = 1029;
    pc[cnt].type = MIOT_TYPE_U16;
    pc[cnt].val.u16 = this->v_co2_;
    cnt++;
  }
  // 电量在米家不重要：首次登录 3 次推送带上，之后 6h 一次，平时不发。
  bool want_batt = this->login_push_count_ < 3 || (now - this->batt_push_ms_ >= ADV_BATT_MS);
  if (want_batt) {
    this->batt_push_ms_ = now;
    pc[cnt].siid = 4;
    pc[cnt].piid = 1003;
    pc[cnt].type = MIOT_TYPE_U8;
    pc[cnt].val.u8 = this->v_batt_;
    cnt++;
  }
  if (cnt == 0)
    return;
  // 合并为单次 ag2 事务（miot_ag2_send 自动按 18B 分片），避免多轮 START 同毫秒碰撞被 App 丢弃。
  int rc = miot_device_send_props_changed(&this->dev_, pc, cnt);
  ESP_LOGI(TAG, "MIoT spec report %u props rc=%d", (unsigned) cnt, rc);
}

int MiotT3Pro::notify_char_(esp32_ble_server::BLECharacteristic *c, const uint8_t *d,
                            size_t len) {
  if (c == nullptr || len == 0)
    return -1;
  if (len + 3 > this->att_mtu_) {
    ESP_LOGW(TAG, "GATT notification length %u exceeds ATT MTU %u", (unsigned) len, this->att_mtu_);
    return -1;
  }
  if (!this->auth_.logged_in)
    ESP_LOGD(TAG, "Sending authentication notification chr=%04X len=%u state=%d", c == this->c10_ ? 0x0010 : 0x0019,
             (unsigned) len, this->auth_.state);
  c->set_value(d, len);
  c->notify();
  // Pace auth/ag2 notifications to avoid Bluedroid TX queue congestion during 11-frame ECDH bursts
  // when Wi-Fi SoftAP shares the 2.4GHz radio with BLE.
  if (!this->auth_.logged_in)
    vTaskDelay(pdMS_TO_TICKS(15));
  return 0;
}

bool MiotT3Pro::is_char_subscribed_(const esp32_ble_server::BLECharacteristic *c) const {
  if (c == this->c10_) return this->c10_sub_;
  if (c == this->c19_) return this->c19_sub_;
  if (c == this->c1a_) return this->c1a_sub_;
  if (c == this->c1b_) return this->c1b_sub_;
  return false;
}

esp32_ble_server::BLECharacteristic *MiotT3Pro::pick_spec_char_() const {
  if (this->spec_rx_char_ != nullptr && this->is_char_subscribed_(this->spec_rx_char_))
    return this->spec_rx_char_;
  if (this->c1a_ != nullptr && this->c1a_sub_)
    return this->c1a_;
  if (this->c10_ != nullptr && this->c10_sub_)
    return this->c10_;
  return this->c1a_ != nullptr ? this->c1a_ : this->c10_;
}

int MiotT3Pro::notify_spec_(void *user, const uint8_t *d, size_t len) {
  auto *self = static_cast<MiotT3Pro *>(user);
  return self->notify_char_(self->pick_spec_char_(), d, len);
}
int MiotT3Pro::notify_0010_(void *user, const uint8_t *d, size_t len) {
  auto *self = static_cast<MiotT3Pro *>(user);
  return self->notify_char_(self->c10_, d, len);
}
int MiotT3Pro::notify_0019_(void *user, const uint8_t *d, size_t len) {
  auto *self = static_cast<MiotT3Pro *>(user);
  return self->notify_char_(self->c19_, d, len);
}

// ---------------------------------------------------------------------------
// 传感器值
// ---------------------------------------------------------------------------
void MiotT3Pro::set_temperature(float v) {
  if (std::isnan(v))
    return;
  this->v_temp_ = v;
  t3pro_update(v, this->v_hum_, this->v_co2_, this->v_batt_);
}

void MiotT3Pro::set_humidity(float v) {
  if (std::isnan(v))
    return;
  uint8_t h = (uint8_t) (v < 0 ? 0 : (v > 100 ? 100 : v));
  this->v_hum_ = h;
  this->has_humidity_ = true;
  t3pro_update(this->v_temp_, this->v_hum_, this->v_co2_, this->v_batt_);
}

void MiotT3Pro::set_co2(float v) {
  if (std::isnan(v) || v < 0)
    return;
  uint16_t c = (uint16_t) lroundf(v);
  this->v_co2_ = c;
  this->has_co2_ = true;
  t3pro_update(this->v_temp_, this->v_hum_, this->v_co2_, this->v_batt_);
}

// ---------------------------------------------------------------------------
// 唤醒直连 / 重新配对 / 持久化
// ---------------------------------------------------------------------------
void MiotT3Pro::trigger_wake(uint32_t duration_ms) {
  if (duration_ms < 5000)
    duration_ms = 5000;
  const uint32_t now = millis();
  this->wake_active_ = true;
  this->wake_started_ms_ = now;
  this->wake_duration_ms_ = duration_ms;
  ESP_LOGI(TAG, "BLE wake window opened for %lu s (solicited advertising)",
           (unsigned long) (duration_ms / 1000));
  if (!this->connected_) {
    this->last_adv_ms_ = now;
    if (this->build_frame_(this->adv_idx_) >= 0)
      this->apply_adv_();
  }
}

void MiotT3Pro::unbind_live() {
  ESP_LOGW(TAG, "Re-pair requested, clearing binding and resuming discovery");
  this->wake_active_ = false;
  nvs_handle_t h;
  esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
  if (err == ESP_OK) {
    err = nvs_erase_key(h, "ident");
    if (err == ESP_ERR_NVS_NOT_FOUND)
      err = ESP_OK;
    if (err == ESP_OK)
      err = nvs_commit(h);
    nvs_close(h);
  }
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Could not clear the binding identity (%s)", esp_err_to_name(err));
    return;
  }
  if (this->connected_) {
    if (this->conn_id_ != 0xFFFF && esp32_ble_server::global_ble_server != nullptr)
      esp_ble_gatts_close(esp32_ble_server::global_ble_server->get_gatts_if(), this->conn_id_);
    miot_auth_on_disconnect(&this->auth_);
  }
  miot_device_session_reset(&this->dev_);
  memset(&this->auth_.id, 0, sizeof(this->auth_.id));
  this->auth_.id.pid = MIOT_PID;
  memcpy(this->auth_.id.mac, this->mac_air_, 6);
  this->auth_.bound = 0;
  this->auth_.logged_in = 0;
  this->was_bound_ = false;
  this->was_logged_in_ = false;
  this->connected_ = false;
  this->conn_id_ = 0xFFFF;
  this->hello_fcnt_ = 1;
  this->build_frame_(0);
  this->apply_adv_();
  ESP_LOGW(TAG, "Discovery advertising resumed, erase rc=%d", (int) err);
}

bool MiotT3Pro::reserve_fcnt_() {
  nvs_handle_t h;
  esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Could not open advertising counter storage (%s)", esp_err_to_name(err));
    return false;
  }

  // The stored limit is exclusive. After a reboot, the whole prior block is skipped.
  uint32_t start = 0;
  err = nvs_get_u32(h, NVS_FCNT_LIMIT, &start);
  if (err == ESP_ERR_NVS_NOT_FOUND && this->fcnt_reserved_until_ == 0) {
    uint32_t legacy = 0;
    err = nvs_get_u32(h, "fcnt", &legacy);
    if (err == ESP_ERR_NVS_NOT_FOUND)
      err = ESP_OK;
    if (err == ESP_OK) {
      // v14 could use any value through 255. The original firmware saved every ten frames.
      start = legacy < 256 ? 256 : legacy + 10;
      if (start < legacy)
        err = ESP_ERR_INVALID_STATE;
    }
  }
  if (err == ESP_OK && (start < 256 || start < this->fcnt_reserved_until_ ||
                        start > UINT32_MAX - FCNT_BLOCK_SIZE))
    err = ESP_ERR_INVALID_STATE;
  if (err == ESP_OK)
    err = nvs_set_u32(h, NVS_FCNT_LIMIT, start + FCNT_BLOCK_SIZE);
  if (err == ESP_OK)
    err = nvs_commit(h);
  nvs_close(h);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Could not reserve advertising counters (%s)", esp_err_to_name(err));
    return false;
  }

  this->next_fcnt_ = start;
  this->fcnt_reserved_until_ = start + FCNT_BLOCK_SIZE;
  return true;
}

void MiotT3Pro::id_save_(void *user, const miot_auth_identity_t *id) {
  (void) user;
  nvs_handle_t h;
  if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK)
    return;
  esp_err_t err = nvs_set_blob(h, "ident", id, sizeof(*id));
  if (err == ESP_OK)
    err = nvs_commit(h);
  nvs_close(h);
  ESP_LOGI(TAG, "Binding identity saved, rc=%d did=%02X%02X%02X%02X", (int) err, id->did[0], id->did[1],
           id->did[2], id->did[3]);
}

bool MiotT3Pro::id_load_(void *user, miot_auth_identity_t *id) {
  (void) user;
  nvs_handle_t h;
  if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK)
    return false;
  size_t len = sizeof(*id);
  esp_err_t err = nvs_get_blob(h, "ident", id, &len);
  nvs_close(h);
  if (err != ESP_OK || len != sizeof(*id))
    return false;
  ESP_LOGI(TAG, "Binding identity loaded, did=%02X%02X%02X%02X", id->did[0], id->did[1], id->did[2],
           id->did[3]);
  return true;
}

// ---------------------------------------------------------------------------
// port 回调
// ---------------------------------------------------------------------------
uint32_t MiotT3Pro::port_time_now_(void *user) {
  (void) user;
  return millis();
}
int MiotT3Pro::port_random_(void *user, uint8_t *out, size_t len) {
  (void) user;
  esp_fill_random(out, len);
  return 0;
}
void MiotT3Pro::port_log_(void *user, int level, const char *tag, const char *fmt, ...) {
  (void) user;
  va_list ap;
  va_start(ap, fmt);
  char buf[192];
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (level == MIOT_LOG_ERROR)
    ESP_LOGE(tag, "%s", buf);
  else if (level == MIOT_LOG_WARN)
    ESP_LOGW(tag, "%s", buf);
  else
    ESP_LOGI(tag, "%s", buf);
}

}  // namespace miot_t3pro
}  // namespace esphome
