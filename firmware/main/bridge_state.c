#include "bridge_state.h"

#include <string.h>

#include "esp_app_desc.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static SemaphoreHandle_t s_lock;
static bridge_status_t s_status;

static void clear_printer_fields(bridge_status_t *st)
{
    st->printer_connected = false;
    st->vid = 0;
    st->pid = 0;
    st->usb_speed = 0;
    memset(st->manufacturer, 0, sizeof(st->manufacturer));
    memset(st->product, 0, sizeof(st->product));
    memset(st->serial, 0, sizeof(st->serial));
    st->num_configurations = 0;
    st->raw_device_len = 0;
    memset(st->raw_device, 0, sizeof(st->raw_device));
    memset(&st->config, 0, sizeof(st->config));
    st->raw_config_len = 0;
    memset(st->raw_config, 0, sizeof(st->raw_config));
}

void bridge_state_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    configASSERT(s_lock);
    memset(&s_status, 0, sizeof(s_status));
    strlcpy(s_status.firmware_version, esp_app_get_description()->version,
            sizeof(s_status.firmware_version));
}

void bridge_state_set_wifi(bool connected, const char *ip)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.wifi_connected = connected;
    memset(s_status.ip, 0, sizeof(s_status.ip));
    if (connected && ip != NULL) {
        strlcpy(s_status.ip, ip, sizeof(s_status.ip));
    }
    xSemaphoreGive(s_lock);
}

void bridge_state_set_printer(const bridge_status_t *printer_fields)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.vid = printer_fields->vid;
    s_status.pid = printer_fields->pid;
    s_status.usb_speed = printer_fields->usb_speed;
    memcpy(s_status.manufacturer, printer_fields->manufacturer, sizeof(s_status.manufacturer));
    memcpy(s_status.product, printer_fields->product, sizeof(s_status.product));
    memcpy(s_status.serial, printer_fields->serial, sizeof(s_status.serial));
    s_status.num_configurations = printer_fields->num_configurations;
    s_status.raw_device_len = printer_fields->raw_device_len;
    memcpy(s_status.raw_device, printer_fields->raw_device, sizeof(s_status.raw_device));
    s_status.config = printer_fields->config;
    s_status.raw_config_len = printer_fields->raw_config_len;
    memcpy(s_status.raw_config, printer_fields->raw_config, sizeof(s_status.raw_config));
    s_status.printer_connected = true;
    xSemaphoreGive(s_lock);
}

void bridge_state_clear_printer(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    clear_printer_fields(&s_status);
    xSemaphoreGive(s_lock);
}

void bridge_state_snapshot(bridge_status_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_status;
    xSemaphoreGive(s_lock);

    out->uptime_s = (uint32_t)(esp_timer_get_time() / 1000000);
    out->rssi = 0;
    if (out->wifi_connected) {
        int rssi = 0;
        if (esp_wifi_sta_get_rssi(&rssi) == ESP_OK) {
            out->rssi = rssi;
        }
    }
}
