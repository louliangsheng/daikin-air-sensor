/**
 * @file gatt_miot.c
 * @brief 0xFE95 服务与 12 特征值的 NimBLE 实现（与真机 3 Pro GATT 表对齐）
 */
#include "gatt_miot.h"

#include <stdbool.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nimble/nimble_port.h"
#include "host/ble_hs.h"
#include "host/util/util.h"

static const char *TAG = "MIOT-GATT";
static const char *const k_fw_ver = "9.9.9_9999";

/* 服务与特征值 UUID（SIG 分配给小米的 MiBeacon 服务 0xFE95）
 * 米家 App 侧的完整形式是 0000FE95-0000-1000-8000-00805F9B34FB */
static const ble_uuid16_t s_svc_uuid = BLE_UUID16_INIT(0xFE95);
static const ble_uuid16_t s_c01_uuid = BLE_UUID16_INIT(0x0001);
static const ble_uuid16_t s_c02_uuid = BLE_UUID16_INIT(0x0002);
static const ble_uuid16_t s_c04_uuid = BLE_UUID16_INIT(0x0004);
static const ble_uuid16_t s_c10_uuid = BLE_UUID16_INIT(0x0010);
static const ble_uuid16_t s_c13_uuid = BLE_UUID16_INIT(0x0013);
static const ble_uuid16_t s_c14_uuid = BLE_UUID16_INIT(0x0014);
static const ble_uuid16_t s_c16_uuid = BLE_UUID16_INIT(0x0016);
static const ble_uuid16_t s_c17_uuid = BLE_UUID16_INIT(0x0017);
static const ble_uuid16_t s_c18_uuid = BLE_UUID16_INIT(0x0018);
static const ble_uuid16_t s_c19_uuid = BLE_UUID16_INIT(0x0019);
static const ble_uuid16_t s_c1a_uuid = BLE_UUID16_INIT(0x001A);
static const ble_uuid16_t s_c1b_uuid = BLE_UUID16_INIT(0x001B);

static miot_auth_t   *s_auth;
static miot_device_t *s_dev;
static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_mtu = BLE_ATT_MTU_DFLT;

static uint16_t s_h01, s_h02, s_h04, s_h10, s_h13, s_h14, s_h16, s_h17, s_h18, s_h19, s_h1a, s_h1b;
static uint16_t s_spec_rx_handle;
static bool s_sub10, s_sub19, s_sub1a, s_sub1b;

/* 各级通道的收发计数，出问题时先看这里：写得进来但没有回包，通常是状态机
 * 停在别的分支；一条写都没有，则是 App 压根没认这个服务。 */
static uint32_t s_wr10, s_wr19, s_wr1a, s_wr1b;

/* 0x0010 是同一条通道上的多路复用：认证命令（A4/A2/24/13，长度 1 或 4）
 * 和认证之后的数据帧（spec，ag2 封装，首字节 0x00）都从这里进来。
 * 按已知认证命令白名单分流，剩下的都交给 spec 层。 */
static int is_auth_cmd(const uint8_t *d, uint16_t len)
{
    if (len == 1 && d[0] == 0xA4) return 1;                    /* 建链 */
    if (len != 4) return 0;
    if (d[1] || d[2] || d[3]) return 0;
    return d[0] == 0x24 || d[0] == 0x13 || (d[0] & 0x7F) == 0x22; /* LOGIN / BIND_OK / REGISTER */
}

static int gatt_read_chr(uint16_t u, struct ble_gatt_access_ctxt *ctxt)
{
    static const uint8_t zero1 = 0;
    static const uint8_t zero16[16] = {0};
    static const uint8_t zero20[20] = {0};

    switch (u) {
    case 0x0002: {
        uint16_t pid = s_auth ? s_auth->id.pid : 0x9AB9;
        uint8_t pid_le[2] = { (uint8_t)(pid & 0xFF), (uint8_t)(pid >> 8) };
        return os_mbuf_append(ctxt->om, pid_le, sizeof(pid_le)) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    case 0x0004:
        return os_mbuf_append(ctxt->om, k_fw_ver, strlen(k_fw_ver)) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    case 0x0013:
        if (s_auth) {
            size_t off = 0, end = sizeof(s_auth->id.did);
            while (off < end && s_auth->id.did[off] == 0x00) off++;
            while (end > off && s_auth->id.did[end - 1] == 0x00) end--;
            if (end > off) {
                return os_mbuf_append(ctxt->om, s_auth->id.did + off, (uint16_t)(end - off)) == 0
                    ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
            }
        }
        return os_mbuf_append(ctxt->om, zero20, sizeof(zero20)) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    case 0x0014:
        if (s_auth && s_auth->bound) {
            return os_mbuf_append(ctxt->om, s_auth->id.bind_key, sizeof(s_auth->id.bind_key)) == 0
                ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
        }
        return os_mbuf_append(ctxt->om, zero16, sizeof(zero16)) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    case 0x0016:
    case 0x0017:
    case 0x0018:
        return os_mbuf_append(ctxt->om, &zero1, 1) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    default:
        return 0;
    }
}

static int gatt_access(uint16_t conn_handle, uint16_t attr_handle,
                       struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle; (void)attr_handle; (void)arg;

    uint16_t u = ble_uuid_u16(ctxt->chr->uuid);

    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        return gatt_read_chr(u, ctxt);
    }
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) {
        return 0;
    }

    uint16_t len = OS_MBUF_PKTLEN(ctxt->om);
    if (len > 512) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;

    uint8_t buf[512];
    uint16_t got = 0;
    if (ble_hs_mbuf_to_flat(ctxt->om, buf, sizeof(buf), &got) != 0) {
        return BLE_ATT_ERR_UNLIKELY;
    }

    switch (u) {
    case 0x0013:
        if (s_auth && got >= 4 && got <= sizeof(s_auth->id.did)) {
            miot_auth_set_did(s_auth, buf, got);
        }
        break;
    case 0x0010:
        s_wr10++;
        /* 命令很短（1B 或 4B），打印首字节足够定位是哪一步 */
        ESP_LOGI(TAG, "wr 0010 #%lu len=%u cmd=%02X", (unsigned long)s_wr10, got, got ? buf[0] : 0);
        if (is_auth_cmd(buf, got)) {
            if (s_auth) miot_auth_on_0010(s_auth, buf, got);
        } else if (s_dev) {
            s_spec_rx_handle = s_h10;
            miot_device_on_rx(s_dev, buf, got);
        }
        break;
    case 0x0019:
        s_wr19++;
        ESP_LOGD(TAG, "wr 0019 #%lu len=%u", (unsigned long)s_wr19, got);
        if (s_auth && !s_auth->logged_in) {
            miot_auth_on_0019(s_auth, buf, got);
        } else if (s_dev) {
            s_spec_rx_handle = s_h19;
            miot_device_on_rx(s_dev, buf, got);
        }
        break;
    case 0x001A:
        s_wr1a++;
        ESP_LOGD(TAG, "wr 001A #%lu len=%u", (unsigned long)s_wr1a, got);
        if (s_auth && !s_auth->logged_in) {
            miot_auth_on_0019(s_auth, buf, got);
        } else if (s_dev) {
            s_spec_rx_handle = s_h1a;
            miot_device_on_rx(s_dev, buf, got);
        }
        break;
    case 0x001B:
        s_wr1b++;
        ESP_LOGD(TAG, "wr 001B #%lu len=%u", (unsigned long)s_wr1b, got);
        if (s_auth && !s_auth->logged_in) {
            miot_auth_on_0019(s_auth, buf, got);
        } else if (s_dev) {
            s_spec_rx_handle = s_h1b;
            miot_device_on_rx(s_dev, buf, got);
        }
        break;
    case 0x0001:
    case 0x0016:
    case 0x0017:
    case 0x0018:
        break;
    default:
        return BLE_ATT_ERR_UNLIKELY;
    }
    return 0;
}

static const struct ble_gatt_chr_def s_chrs[] = {
    {
        .uuid = &s_c01_uuid.u,
        .access_cb = gatt_access,
        .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_NOTIFY,
        .val_handle = &s_h01,
    },
    {
        .uuid = &s_c02_uuid.u,
        .access_cb = gatt_access,
        .flags = BLE_GATT_CHR_F_READ,
        .val_handle = &s_h02,
    },
    {
        .uuid = &s_c04_uuid.u,
        .access_cb = gatt_access,
        .flags = BLE_GATT_CHR_F_READ,
        .val_handle = &s_h04,
    },
    {
        .uuid = &s_c10_uuid.u,
        .access_cb = gatt_access,
        .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_NOTIFY,
        .val_handle = &s_h10,
    },
    {
        .uuid = &s_c13_uuid.u,
        .access_cb = gatt_access,
        .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
        .val_handle = &s_h13,
    },
    {
        .uuid = &s_c14_uuid.u,
        .access_cb = gatt_access,
        .flags = BLE_GATT_CHR_F_READ,
        .val_handle = &s_h14,
    },
    {
        .uuid = &s_c16_uuid.u,
        .access_cb = gatt_access,
        .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_NOTIFY,
        .val_handle = &s_h16,
    },
    {
        .uuid = &s_c17_uuid.u,
        .access_cb = gatt_access,
        .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_NOTIFY,
        .val_handle = &s_h17,
    },
    {
        .uuid = &s_c18_uuid.u,
        .access_cb = gatt_access,
        .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_NOTIFY,
        .val_handle = &s_h18,
    },
    {
        .uuid = &s_c19_uuid.u,
        .access_cb = gatt_access,
        .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_NOTIFY,
        .val_handle = &s_h19,
    },
    {
        .uuid = &s_c1a_uuid.u,
        .access_cb = gatt_access,
        .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_NOTIFY,
        .val_handle = &s_h1a,
    },
    {
        .uuid = &s_c1b_uuid.u,
        .access_cb = gatt_access,
        .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_NOTIFY,
        .val_handle = &s_h1b,
    },
    { 0 },
};

static const struct ble_gatt_svc_def s_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &s_svc_uuid.u,
        .characteristics = s_chrs,
    },
    { 0 },
};

void gatt_miot_register_svcs(void)
{
    int rc = ble_gatts_count_cfg(s_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "count_cfg rc=%d", rc);
        return;
    }
    rc = ble_gatts_add_svcs(s_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "add_svcs rc=%d", rc);
        return;
    }
    ESP_LOGI(TAG, "0xFE95 service registered (12 chars)");
}

void gatt_miot_bind(miot_auth_t *auth, miot_device_t *dev)
{
    s_auth = auth;
    s_dev = dev;
}

void gatt_miot_on_connect(uint16_t conn_handle, uint16_t mtu)
{
    s_conn = conn_handle;
    s_mtu = mtu ? mtu : BLE_ATT_MTU_DFLT;
    s_wr10 = s_wr19 = s_wr1a = s_wr1b = 0;
    s_spec_rx_handle = 0;
    s_sub10 = s_sub19 = s_sub1a = s_sub1b = false;
    ESP_LOGI(TAG, "connected conn=%u mtu=%u", conn_handle, s_mtu);
}

void gatt_miot_on_disconnect(void)
{
    ESP_LOGI(TAG, "disconnected (wr 0010=%lu 0019=%lu 001A=%lu 001B=%lu)",
             (unsigned long)s_wr10, (unsigned long)s_wr19,
             (unsigned long)s_wr1a, (unsigned long)s_wr1b);
    s_conn = BLE_HS_CONN_HANDLE_NONE;
    s_mtu = BLE_ATT_MTU_DFLT;
    s_spec_rx_handle = 0;
    s_sub10 = s_sub19 = s_sub1a = s_sub1b = false;
}

void gatt_miot_on_subscribe(uint16_t attr_handle, uint8_t cur_notify)
{
    bool en = cur_notify != 0;
    if (attr_handle == s_h10) s_sub10 = en;
    else if (attr_handle == s_h19) s_sub19 = en;
    else if (attr_handle == s_h1a) s_sub1a = en;
    else if (attr_handle == s_h1b) s_sub1b = en;
}

void gatt_miot_dump_handles(void)
{
    ESP_LOGI(TAG, "handles: 0002=%u 0004=%u 0010=%u 0013=%u 0014=%u 0019=%u 001A=%u 001B=%u",
             s_h02, s_h04, s_h10, s_h13, s_h14, s_h19, s_h1a, s_h1b);
}

void gatt_miot_on_mtu(uint16_t mtu)
{
    s_mtu = mtu ? mtu : BLE_ATT_MTU_DFLT;
    ESP_LOGI(TAG, "mtu -> %u", s_mtu);
}

int gatt_miot_is_connected(void)
{
    return s_conn != BLE_HS_CONN_HANDLE_NONE;
}

static uint16_t s_notify_fail;

static int notify_chr(uint16_t handle, const uint8_t *d, size_t len)
{
    if (s_conn == BLE_HS_CONN_HANDLE_NONE || handle == 0) return -1;

    uint16_t max = s_mtu > 3 ? (uint16_t)(s_mtu - 3) : 20;
    if (len > max) {
        /* 协议层没按 MTU 分片，说明对端协商出来的 MTU 比预期小（或没协商）。
         * 直接截断会送出半帧，宁可不发。 */
        ESP_LOGW(TAG, "notify h=%u len=%u > mtu-3=%u, dropped", handle, (unsigned)len, max);
        return -1;
    }

    struct os_mbuf *om = ble_hs_mbuf_from_flat(d, (uint16_t)len);
    if (!om) return -1;

    int rc = ble_gatts_notify_custom(s_conn, handle, om);
    if (rc != 0 && rc != BLE_HS_EDONE) {
        if (s_notify_fail < 6) {
            s_notify_fail++;
            ESP_LOGW(TAG, "notify h=%u len=%u rc=%d (nobody subscribed?)",
                     handle, (unsigned)len, rc);
        }
    } else {
        s_notify_fail = 0;
        if (s_auth && !s_auth->logged_in) {
            vTaskDelay(pdMS_TO_TICKS(15));
        }
    }
    return (rc == 0 || rc == BLE_HS_EDONE) ? 0 : -1;
}

static bool handle_subscribed(uint16_t h)
{
    if (h == s_h10) return s_sub10;
    if (h == s_h19) return s_sub19;
    if (h == s_h1a) return s_sub1a;
    if (h == s_h1b) return s_sub1b;
    return false;
}

static uint16_t pick_spec_handle(void)
{
    if (s_spec_rx_handle != 0 && handle_subscribed(s_spec_rx_handle)) return s_spec_rx_handle;
    if (s_h1a != 0 && s_sub1a) return s_h1a;
    if (s_h10 != 0 && s_sub10) return s_h10;
    return s_h1a ? s_h1a : s_h10;
}

int gatt_miot_notify_spec(void *user, const uint8_t *d, size_t len)
{
    (void)user;
    return notify_chr(pick_spec_handle(), d, len);
}

int gatt_miot_notify_auth_0010(void *user, const uint8_t *d, size_t len)
{
    (void)user;
    return notify_chr(s_h10, d, len);
}

int gatt_miot_notify_auth_0019(void *user, const uint8_t *d, size_t len)
{
    (void)user;
    return notify_chr(s_h19, d, len);
}
