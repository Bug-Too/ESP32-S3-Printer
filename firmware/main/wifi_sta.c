#include "wifi_sta.h"

#include <string.h>

#include "bridge_state.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "mdns.h"
#include "sdkconfig.h"
#include "wifi_hint.h"

#define RETRY_FIRST_MS 1000
#define RETRY_MAX_MS 30000
#define STATUS_PORT 80

static const char *TAG = "wifi";

static esp_timer_handle_t s_retry_timer;
static portMUX_TYPE s_retry_lock = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_retry_ms = RETRY_FIRST_MS;

/* Returns the wait before the next attempt and doubles the one after it, up to the ceiling. */
static uint32_t take_retry_delay_ms(void)
{
    portENTER_CRITICAL(&s_retry_lock);
    uint32_t delay_ms = s_retry_ms;
    s_retry_ms = (delay_ms * 2 > RETRY_MAX_MS) ? RETRY_MAX_MS : delay_ms * 2;
    portEXIT_CRITICAL(&s_retry_lock);
    return delay_ms;
}

static void reset_retry_delay(void)
{
    portENTER_CRITICAL(&s_retry_lock);
    s_retry_ms = RETRY_FIRST_MS;
    portEXIT_CRITICAL(&s_retry_lock);
}

/* Arms the retry timer. Never sleeps, so it is safe inside an event handler. */
static uint32_t schedule_retry(void)
{
    uint32_t delay_ms = take_retry_delay_ms();
    esp_timer_stop(s_retry_timer); /* fine if it was not running */
    esp_err_t err = esp_timer_start_once(s_retry_timer, (uint64_t)delay_ms * 1000);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not schedule the next Wi-Fi attempt: %s", esp_err_to_name(err));
    }
    return delay_ms;
}

static void try_connect(void)
{
    esp_err_t err = esp_wifi_connect();
    if (err != ESP_OK) {
        uint32_t delay_ms = schedule_retry();
        ESP_LOGW(TAG, "Could not start a Wi-Fi attempt (%s). Trying again in %u s.",
                 esp_err_to_name(err), (unsigned)(delay_ms / 1000));
    }
}

static void on_retry_timer(void *arg)
{
    (void)arg;
    try_connect();
}

/* wifi_hint.c carries its own copy of these numbers so it can be tested on a PC. */
_Static_assert(WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT == 15 && WIFI_REASON_BEACON_TIMEOUT == 200 &&
                   WIFI_REASON_NO_AP_FOUND == 201 && WIFI_REASON_AUTH_FAIL == 202 &&
                   WIFI_REASON_HANDSHAKE_TIMEOUT == 204 &&
                   WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY == 210 &&
                   WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD == 211 &&
                   WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD == 212,
               "wifi_hint.c must use the same reason numbers as ESP-IDF");

static const char *reason_hint(uint8_t reason)
{
    return wifi_problem_text(wifi_problem_from_reason(reason));
}

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    if (id == WIFI_EVENT_STA_START) {
        ESP_LOGI(TAG, "Joining Wi-Fi \"%s\"", CONFIG_BRIDGE_WIFI_SSID);
        try_connect();
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *event = data;
        bridge_state_set_wifi(false, NULL);
        uint32_t delay_ms = schedule_retry();
        ESP_LOGW(TAG, "Not connected to Wi-Fi \"%s\": %s (reason %d). Trying again in %u s.",
                 CONFIG_BRIDGE_WIFI_SSID, reason_hint(event->reason), event->reason,
                 (unsigned)(delay_ms / 1000));
    }
}

static void on_ip_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    if (id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = data;
        char ip[16];
        esp_ip4addr_ntoa(&event->ip_info.ip, ip, sizeof(ip));
        reset_retry_delay();
        bridge_state_set_wifi(true, ip);
        ESP_LOGI(TAG, "Connected. Status page: http://%s.local/ or http://%s/",
                 CONFIG_BRIDGE_HOSTNAME, ip);
    } else if (id == IP_EVENT_STA_LOST_IP) {
        bridge_state_set_wifi(false, NULL);
        ESP_LOGW(TAG, "The network address was lost.");
    }
}

static void start_mdns(void)
{
    esp_err_t err = mdns_init();
    if (err == ESP_OK) {
        err = mdns_hostname_set(CONFIG_BRIDGE_HOSTNAME);
    }
    if (err == ESP_OK) {
        err = mdns_instance_name_set("Printer bridge");
    }
    if (err == ESP_OK) {
        err = mdns_service_add(NULL, "_http", "_tcp", STATUS_PORT, NULL, 0);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "The name %s.local will not work (%s). Use the IP address instead.",
                 CONFIG_BRIDGE_HOSTNAME, esp_err_to_name(err));
    }
}

/* Logs and gives up on Wi-Fi instead of restarting: the bridge must still report the printer. */
#define WIFI_TRY(call)                                                              \
    do {                                                                            \
        esp_err_t err_ = (call);                                                    \
        if (err_ != ESP_OK) {                                                       \
            ESP_LOGE(TAG, "Wi-Fi is off: %s failed (%s)", #call, esp_err_to_name(err_)); \
            return;                                                                 \
        }                                                                           \
    } while (0)

void wifi_sta_start(void)
{
    const size_t ssid_len = strlen(CONFIG_BRIDGE_WIFI_SSID);
    const size_t password_len = strlen(CONFIG_BRIDGE_WIFI_PASSWORD);
    wifi_config_t wifi_config = {0};

    if (ssid_len == 0) {
        ESP_LOGE(TAG, "The Wi-Fi name is not set, so Wi-Fi stays off. Put it in "
                      "firmware/sdkconfig.defaults.local, delete firmware/sdkconfig, "
                      "then build and flash again.");
        return;
    }
    if (ssid_len > sizeof(wifi_config.sta.ssid) || password_len > sizeof(wifi_config.sta.password)) {
        ESP_LOGE(TAG, "The Wi-Fi name (at most 32 bytes) or password (at most 64) is too long, "
                      "so Wi-Fi stays off.");
        return;
    }

    esp_netif_t *netif = esp_netif_create_default_wifi_sta();
    if (netif == NULL) {
        ESP_LOGE(TAG, "Wi-Fi is off: could not create the network interface");
        return;
    }
    WIFI_TRY(esp_netif_set_hostname(netif, CONFIG_BRIDGE_HOSTNAME));

    const esp_timer_create_args_t timer_args = {
        .callback = on_retry_timer,
        .name = "wifi_retry",
    };
    WIFI_TRY(esp_timer_create(&timer_args, &s_retry_timer));

    wifi_init_config_t init_config = WIFI_INIT_CONFIG_DEFAULT();
    WIFI_TRY(esp_wifi_init(&init_config));
    WIFI_TRY(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL,
                                                 NULL));
    WIFI_TRY(esp_event_handler_instance_register(IP_EVENT, ESP_EVENT_ANY_ID, on_ip_event, NULL,
                                                 NULL));

    memcpy(wifi_config.sta.ssid, CONFIG_BRIDGE_WIFI_SSID, ssid_len);
    memcpy(wifi_config.sta.password, CONFIG_BRIDGE_WIFI_PASSWORD, password_len);
    /* Where several access points share the name, join the strongest one. */
    wifi_config.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    wifi_config.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    wifi_config.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;

    /* The name and password come from the build, so nothing is saved to flash. */
    WIFI_TRY(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    WIFI_TRY(esp_wifi_set_mode(WIFI_MODE_STA));
    WIFI_TRY(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    /* Power saving adds delay to every packet; the bridge is mains powered. */
    WIFI_TRY(esp_wifi_set_ps(WIFI_PS_NONE));

    start_mdns();

    WIFI_TRY(esp_wifi_start());
}
