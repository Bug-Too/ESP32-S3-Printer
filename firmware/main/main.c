/*
 * Printer bridge, step 2 ("Print"): join Wi-Fi, notice the printer on USB, show
 * what it supports on a status page, and pass print jobs on to it. See docs/superpowers/specs/2026-12-18-printer-bridge-design.md.
 */
#include "bridge_state.h"
#include "esp_app_desc.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "log_capture.h"
#include "nvs_flash.h"
#include "print_server.h"
#include "status_server.h"
#include "updater.h"
#include "usb_printer.h"
#include "wifi_sta.h"

static const char *TAG = "bridge";

/* Wi-Fi keeps its radio calibration here. A damaged store is wiped, never fatal. */
static void start_storage(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        err = nvs_flash_erase();
        if (err == ESP_OK) {
            err = nvs_flash_init();
        }
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Settings storage is not available (%s)", esp_err_to_name(err));
    }
}

void app_main(void)
{
    log_capture_start();
    ESP_LOGI(TAG, "Printer bridge %s starting", esp_app_get_description()->version);

    bridge_state_init();
    updater_watch_trial();
    start_storage();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    /* USB first and on its own: the printer is reported even when Wi-Fi never comes up. */
    usb_printer_start();
    wifi_sta_start();
    status_server_start();
    print_server_start();
}
