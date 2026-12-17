/*
 * ble_server.c - NimBLE GATT server for motion controller
 *
 * Implements the BLE service with a write-only characteristic for
 * receiving joystick data. Optionally includes a debug characteristic
 * for runtime log level control.
 */

#include "ble_server.h"
#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_nimble_hci.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "battery_monitor.h"
#include "tmc2209_diagnostics.h"
#include "tmc2209_uart.h"   /* TMC_NUM_DRIVERS */
#include <string.h>
#include <stdio.h>
#include <math.h>

/* Name advertised in the scan response and exposed via the GAP service. */
#define BLE_DEVICE_NAME  "MotionCtrl"

static const char *TAG = "BLE";
static const char *TAG_DATA = "BLE_DATA";

/* Queue handle for sending joystick data to motor control task */
static QueueHandle_t s_joystick_queue = NULL;

/* BLE UUIDs */
static const ble_uuid128_t service_uuid =
    BLE_UUID128_INIT(0x4b, 0x91, 0x31, 0xc3, 0xc9, 0xc5, 0xcc, 0x8f,
                     0x9e, 0x45, 0xb5, 0x1f, 0x01, 0xc2, 0xaf, 0x4f);

static const ble_uuid128_t joystick_char_uuid =
    BLE_UUID128_INIT(0xa8, 0x26, 0x1b, 0x36, 0x07, 0xea, 0xf5, 0xb7,
                     0x88, 0x46, 0xe1, 0x36, 0x3e, 0x48, 0xb5, 0xbe);

#ifdef CONFIG_MOTION_DEBUG_BLE_CONTROL
static const ble_uuid128_t debug_char_uuid =
    BLE_UUID128_INIT(0xa9, 0x26, 0x1b, 0x36, 0x07, 0xea, 0xf5, 0xb7,
                     0x88, 0x46, 0xe1, 0x36, 0x3e, 0x48, 0xb5, 0xbe);
#endif

/* Telemetry characteristic: robot -> app, read and notify.  Its UUID continues
 * the sequence of the joystick and debug characteristics. */
static const ble_uuid128_t telemetry_char_uuid =
    BLE_UUID128_INIT(0xaa, 0x26, 0x1b, 0x36, 0x07, 0xea, 0xf5, 0xb7,
                     0x88, 0x46, 0xe1, 0x36, 0x3e, 0x48, 0xb5, 0xbe);

/* Attribute handle NimBLE fills in for the telemetry value, needed to notify. */
static uint16_t s_telemetry_handle = 0;
static bool s_telemetry_subscribed = false;

/* Last frame published, so a plain read returns something sensible.
 * Sized for the battery field plus one entry per driver, with room to spare. */
static char s_telemetry_frame[128] = "";

static uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static uint8_t own_addr_type;

/* Forward declarations */
static int ble_gap_event(struct ble_gap_event *event, void *arg);
static int gatt_chr_access(uint16_t conn_handle, uint16_t attr_handle,
                           struct ble_gatt_access_ctxt *ctxt, void *arg);

/* --------------------------------------------------------------------------
 * GATT service definition
 * -------------------------------------------------------------------------- */
static const struct ble_gatt_svc_def gatt_svr_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &service_uuid.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                /* Joystick data characteristic - write only */
                .uuid = &joystick_char_uuid.u,
                .access_cb = gatt_chr_access,
                .arg = (void *)0,  /* tag: joystick */
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
            },
#ifdef CONFIG_MOTION_DEBUG_BLE_CONTROL
            {
                /* Debug log level characteristic - write only */
                .uuid = &debug_char_uuid.u,
                .access_cb = gatt_chr_access,
                .arg = (void *)1,  /* tag: debug */
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
            },
#endif
            {
                /* Telemetry - notify only, plus read for a one-off poll.
                 * NimBLE adds the CCCD for a notify characteristic itself. */
                .uuid = &telemetry_char_uuid.u,
                .access_cb = gatt_chr_access,
                .arg = (void *)2,  /* tag: telemetry */
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
                .val_handle = &s_telemetry_handle,
            },
            { 0 }, /* Terminator */
        },
    },
    { 0 }, /* Terminator */
};

/* Range limits for the joystick payload, matching joystick_data_t in
 * kinematics.h.  These values arrive from an unauthenticated BLE peer and
 * are fed straight into motor speeds, so they are checked, not trusted. */
#define JOYSTICK_SPEED_MAX     100.0f
#define JOYSTICK_ANGLE_MAX     180.0f
#define JOYSTICK_ROTATION_MAX  100.0f

static bool joystick_data_in_range(const joystick_data_t *d)
{
    /* isfinite() first: sscanf("%f") accepts "nan" and "inf", and the
     * (int32_t) cast at the end of kinematics_compute() is undefined
     * behaviour for either. */
    if (!isfinite(d->speed) || !isfinite(d->angle) || !isfinite(d->rotation)) {
        return false;
    }

    return d->speed    >= 0.0f
        && d->speed    <= JOYSTICK_SPEED_MAX
        && d->angle    >= -JOYSTICK_ANGLE_MAX
        && d->angle    <= JOYSTICK_ANGLE_MAX
        && d->rotation >= -JOYSTICK_ROTATION_MAX
        && d->rotation <= JOYSTICK_ROTATION_MAX;
}

/* --------------------------------------------------------------------------
 * GATT characteristic access callback
 * -------------------------------------------------------------------------- */
static int gatt_chr_access(uint16_t conn_handle, uint16_t attr_handle,
                           struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    int chr_tag = (int)(intptr_t)arg;

    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        if (chr_tag != 2) {
            return BLE_ATT_ERR_READ_NOT_PERMITTED;
        }
        /* Empty until the first publish; the app treats an unparseable frame
         * as "no telemetry" and shows a dash. */
        int rc = os_mbuf_append(ctxt->om, s_telemetry_frame,
                                strlen(s_telemetry_frame));
        return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }

    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }

    /* Read the written data */
    uint16_t om_len = OS_MBUF_PKTLEN(ctxt->om);
    if (om_len == 0 || om_len > 128) {
        return 0;  /* Silently reject */
    }

    char buf[129];
    uint16_t copy_len = om_len;
    int rc = ble_hs_mbuf_to_flat(ctxt->om, buf, sizeof(buf) - 1, &copy_len);
    if (rc != 0) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    buf[copy_len] = '\0';

    if (chr_tag == 0) {
        /* ---- Joystick data characteristic ---- */
        joystick_data_t data;
        int result = sscanf(buf, "<1,%f>\n<2,%f>\n<3,%f>",
                            &data.speed, &data.angle, &data.rotation);

        if (result != 3) {
            ESP_LOGW(TAG_DATA, "Malformed data (parsed %d/3 fields)", result);
        } else if (!joystick_data_in_range(&data)) {
            /* Dropped, not clamped: a packet this far outside the protocol
             * is not a command whose intent can be guessed.  The 2 s data
             * timeout and the ISR watchdog still stop the motors if no
             * valid packet follows. */
            ESP_LOGW(TAG_DATA, "Out-of-range data dropped: speed=%.2f angle=%.2f rotation=%.2f",
                     data.speed, data.angle, data.rotation);
        } else {
            ESP_LOGD(TAG_DATA, "RX speed=%.2f angle=%.2f rotation=%.2f",
                     data.speed, data.angle, data.rotation);

            if (s_joystick_queue != NULL) {
                /* Non-blocking send - if queue is full, drop oldest */
                xQueueOverwrite(s_joystick_queue, &data);
            }
        }
    }
#ifdef CONFIG_MOTION_DEBUG_BLE_CONTROL
    else if (chr_tag == 1) {
        /* ---- Debug log level characteristic ---- */
        char tag_name[32];
        int level;
        int result = sscanf(buf, "<LOG,%31[^,],%d>", tag_name, &level);
        if (result == 2 && level >= 0 && level <= 5) {
            esp_log_level_set(tag_name, (esp_log_level_t)level);
            ESP_LOGI(TAG, "Log level for '%s' set to %d", tag_name, level);
        } else {
            ESP_LOGW(TAG, "Malformed debug command: %s", buf);
        }
    }
#endif

    return 0;
}

void ble_server_publish_telemetry(void)
{
    size_t used = 0;
    float volts = 0.0f;

    /* Battery is optional: the field is simply absent when no divider is
     * fitted, rather than reporting a fabricated 0 V. */
    if (battery_monitor_read(&volts)) {
        used += snprintf(s_telemetry_frame + used, sizeof(s_telemetry_frame) - used,
                         "<V,%.2f>", volts);
    } else {
        s_telemetry_frame[0] = '\0';
    }

    /* One entry per driver that has answered. A driver that never replied is
     * omitted, so the app can distinguish "not reporting" from "healthy". */
    for (int addr = 0; addr < TMC_NUM_DRIVERS; addr++) {
        tmc_driver_status_t status;
        if (!tmc2209_diagnostics_get(addr, &status) || !status.valid) {
            continue;
        }
        if (used >= sizeof(s_telemetry_frame) - 1) {
            break;
        }
        used += snprintf(s_telemetry_frame + used, sizeof(s_telemetry_frame) - used,
                         "<T,%d,%u,%02X>", addr, status.band, status.faults);
    }

    if (!s_telemetry_subscribed || s_conn_handle == BLE_HS_CONN_HANDLE_NONE) {
        return;
    }
    if (s_telemetry_frame[0] == '\0') {
        return;  /* Nothing to report yet. */
    }

    struct os_mbuf *om = ble_hs_mbuf_from_flat(s_telemetry_frame,
                                               strlen(s_telemetry_frame));
    if (om == NULL) {
        ESP_LOGW(TAG, "Out of mbufs; dropping telemetry frame");
        return;
    }

    /* ble_gatts_notify_custom() consumes the mbuf on both paths, so there is
     * nothing to free here even when it fails. */
    int rc = ble_gatts_notify_custom(s_conn_handle, s_telemetry_handle, om);
    if (rc != 0) {
        ESP_LOGW(TAG, "Telemetry notify failed: %d", rc);
    }
}

bool ble_server_is_connected(void)
{
    return (s_conn_handle != BLE_HS_CONN_HANDLE_NONE);
}

/* --------------------------------------------------------------------------
 * GAP event handler
 * -------------------------------------------------------------------------- */
static int ble_gap_event(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        ESP_LOGI(TAG, "Connection %s (handle=%d, status=%d)",
                 event->connect.status == 0 ? "established" : "failed",
                 event->connect.conn_handle,
                 event->connect.status);
        if (event->connect.status == 0) {
            s_conn_handle = event->connect.conn_handle;
        } else {
            /* Connection failed - restart advertising */
            ble_server_start_advertising();
        }
        break;

    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "Disconnected (reason=%d)", event->disconnect.reason);
        s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
        s_telemetry_subscribed = false;

        /* Send zero-speed command so motors stop on disconnect */
        if (s_joystick_queue != NULL) {
            joystick_data_t zero = { .speed = 0.0f, .angle = 0.0f, .rotation = 0.0f };
            xQueueOverwrite(s_joystick_queue, &zero);
            ESP_LOGI(TAG, "Sent zero-speed command (disconnect safety)");
        }

        /* Restart advertising after disconnect */
        ble_server_start_advertising();
        break;

    case BLE_GAP_EVENT_ADV_COMPLETE:
        ESP_LOGI(TAG, "Advertising complete");
        ble_server_start_advertising();
        break;

    case BLE_GAP_EVENT_CONN_UPDATE:
    case BLE_GAP_EVENT_CONN_UPDATE_REQ:
        /* Connection parameter updates - nothing to do */
        break;

    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == s_telemetry_handle) {
            s_telemetry_subscribed = event->subscribe.cur_notify;
            ESP_LOGI(TAG, "Telemetry notifications %s",
                     s_telemetry_subscribed ? "enabled" : "disabled");
        }
        break;

    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "MTU updated: conn_handle=%d, mtu=%d",
                 event->mtu.conn_handle, event->mtu.value);
        break;

    default:
        break;
    }

    return 0;
}

/* --------------------------------------------------------------------------
 * Advertising
 * -------------------------------------------------------------------------- */
void ble_server_start_advertising(void)
{
    struct ble_gap_adv_params adv_params;
    struct ble_hs_adv_fields fields;
    struct ble_hs_adv_fields rsp_fields;
    int rc;

    memset(&fields, 0, sizeof(fields));
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.uuids128 = (ble_uuid128_t[]){ service_uuid };
    fields.num_uuids128 = 1;
    fields.uuids128_is_complete = 1;

    rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "Error setting adv fields: %d", rc);
        return;
    }

    /* Scan response with device name */
    memset(&rsp_fields, 0, sizeof(rsp_fields));
    const char *name = ble_svc_gap_device_name();
    rsp_fields.name = (uint8_t *)name;
    rsp_fields.name_len = strlen(name);
    rsp_fields.name_is_complete = 1;

    rc = ble_gap_adv_rsp_set_fields(&rsp_fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "Error setting scan response: %d", rc);
        return;
    }

    memset(&adv_params, 0, sizeof(adv_params));
    adv_params.conn_mode = BLE_GAP_CONN_MODE_UND;
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;

    rc = ble_gap_adv_start(own_addr_type, NULL, BLE_HS_FOREVER,
                           &adv_params, ble_gap_event, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "Error starting advertising: %d", rc);
        return;
    }

    ESP_LOGI(TAG, "Advertising started as '%s'", name);
}

/* --------------------------------------------------------------------------
 * NimBLE host sync callback
 * -------------------------------------------------------------------------- */
static void ble_on_sync(void)
{
    int rc;

    rc = ble_hs_util_ensure_addr(0);
    if (rc != 0) {
        ESP_LOGE(TAG, "Error ensuring address: %d", rc);
        return;
    }

    rc = ble_hs_id_infer_auto(0, &own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "Error inferring address type: %d", rc);
        return;
    }

    uint8_t addr_val[6];
    ble_hs_id_copy_addr(own_addr_type, addr_val, NULL);
    ESP_LOGI(TAG, "Device address: %02X:%02X:%02X:%02X:%02X:%02X",
             addr_val[5], addr_val[4], addr_val[3],
             addr_val[2], addr_val[1], addr_val[0]);

    ble_server_start_advertising();
}

static void ble_on_reset(int reason)
{
    ESP_LOGE(TAG, "BLE host reset, reason=%d", reason);
}

/* --------------------------------------------------------------------------
 * NimBLE host task
 * -------------------------------------------------------------------------- */
static void ble_host_task(void *param)
{
    ESP_LOGI(TAG, "NimBLE host task started");
    nimble_port_run();  /* This function returns only when nimble_port_stop() is called */
    nimble_port_freertos_deinit();
}

/* --------------------------------------------------------------------------
 * BLE server initialization
 * -------------------------------------------------------------------------- */
esp_err_t ble_server_init(QueueHandle_t joystick_queue)
{
    s_joystick_queue = joystick_queue;

    ESP_LOGI(TAG, "Initializing NimBLE stack");

    /* Initialize NimBLE */
    int rc = nimble_port_init();
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init() failed: %d", rc);
        return ESP_FAIL;
    }

    /* Configure the NimBLE host */
    ble_hs_cfg.reset_cb = ble_on_reset;
    ble_hs_cfg.sync_cb = ble_on_sync;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;

    /* Initialize GATT service */
    ble_svc_gap_init();
    ble_svc_gatt_init();

    /* Set device name -- must come AFTER ble_svc_gap_init().  With
     * CONFIG_BT_NIMBLE_STATIC_TO_DYNAMIC=y, the default in ESP-IDF 6.0,
     * ble_svc_gap_init() resets the name to
     * CONFIG_BT_NIMBLE_SVC_GAP_DEVICE_NAME ("nimble"), so a name set
     * before it is silently lost. */
    rc = ble_svc_gap_device_name_set(BLE_DEVICE_NAME);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_svc_gap_device_name_set() failed: %d", rc);
        return ESP_FAIL;
    }

    rc = ble_gatts_count_cfg(gatt_svr_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gatts_count_cfg() failed: %d", rc);
        return ESP_FAIL;
    }

    rc = ble_gatts_add_svcs(gatt_svr_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gatts_add_svcs() failed: %d", rc);
        return ESP_FAIL;
    }

    /* Start the NimBLE host task */
    nimble_port_freertos_init(ble_host_task);

    ESP_LOGI(TAG, "BLE server initialized");
    return ESP_OK;
}
