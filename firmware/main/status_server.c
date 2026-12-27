#include "status_server.h"

#include <stdlib.h>

#include "bridge_state.h"
#include "bridge_status.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "log_capture.h"
#include "updater.h"

#define STATUS_PORT 80

static const char *TAG = "status";

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");

static void set_headers(httpd_req_t *req, const char *content_type)
{
    httpd_resp_set_type(req, content_type);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
}

static esp_err_t out_of_memory(httpd_req_t *req)
{
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "The bridge is out of memory");
    return ESP_FAIL;
}

static esp_err_t get_index(httpd_req_t *req)
{
    set_headers(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, index_html_start, index_html_end - index_html_start);
}

static esp_err_t get_status_json(httpd_req_t *req)
{
    /* The record is about 1 KB: too big for this task's stack. */
    bridge_status_t *status = malloc(sizeof(*status));
    if (status == NULL) {
        return out_of_memory(req);
    }
    bridge_state_snapshot(status);

    size_t length = bridge_status_to_json(status, NULL, 0);
    char *json = malloc(length + 1);
    if (json == NULL) {
        free(status);
        return out_of_memory(req);
    }
    bridge_status_to_json(status, json, length + 1);
    free(status);

    set_headers(req, "application/json");
    esp_err_t err = httpd_resp_send(req, json, (ssize_t)length);
    free(json);
    return err;
}

static esp_err_t get_log_txt(httpd_req_t *req)
{
    char *text = malloc(LOG_CAPTURE_SIZE);
    if (text == NULL) {
        return out_of_memory(req);
    }
    size_t length = log_capture_read(text, LOG_CAPTURE_SIZE);

    set_headers(req, "text/plain; charset=utf-8");
    esp_err_t err = httpd_resp_send(req, text, (ssize_t)length);
    free(text);
    return err;
}

void status_server_start(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = STATUS_PORT;
    config.stack_size = UPDATER_STACK_BYTES;
    /* A browser tab left open must not lock other people out. */
    config.lru_purge_enable = true;

    httpd_handle_t server = NULL;
    esp_err_t err = httpd_start(&server, &config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "The status page is off: could not start the web server (%s)",
                 esp_err_to_name(err));
        return;
    }

    static const httpd_uri_t ROUTES[] = {
        {.uri = "/", .method = HTTP_GET, .handler = get_index},
        {.uri = "/status.json", .method = HTTP_GET, .handler = get_status_json},
        {.uri = "/log.txt", .method = HTTP_GET, .handler = get_log_txt},
    };
    for (size_t i = 0; i < sizeof(ROUTES) / sizeof(ROUTES[0]); i++) {
        err = httpd_register_uri_handler(server, &ROUTES[i]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Could not serve %s (%s)", ROUTES[i].uri, esp_err_to_name(err));
        }
    }
    updater_add_routes(server);
    ESP_LOGI(TAG, "Status page ready on port %d", STATUS_PORT);
}
