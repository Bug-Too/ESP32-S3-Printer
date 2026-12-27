#include "updater.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "bridge_state.h"
#include "bridge_status.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#include "update_rules.h"
#include "usb_channel.h"

/* The public key as hex, from firmware/update_public_key.txt. Without it, updates are off. */
#ifndef BRIDGE_UPDATE_KEY
#define BRIDGE_UPDATE_KEY ""
#endif

#define SHA256_BYTES 32
#define MAX_KEY_BYTES 128
#define MAX_SIGNATURE_BYTES 80
#define PIECE_BYTES 4096
#define MAX_SILENT_READS 4 /* each lasts as long as the server's receive timeout */
#define TRIAL_POLL_MS 1000
#define TRIAL_STACK_BYTES 4096
#define RESTART_DELAY_MS 1000 /* lets the answer reach the sender */

static const char *TAG = "update";

static mbedtls_pk_context s_key;
static atomic_bool s_ready; /* the bridge would accept an update */
static update_ticket_t s_ticket; /* touched only by the web server's task */
static char s_running[UPDATE_SHA256_HEX + 1];

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* ---- Trial ---- */

static bool on_trial(void)
{
    esp_ota_img_states_t state;
    return esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
           state == ESP_OTA_IMG_PENDING_VERIFY;
}

static bool wifi_connected(void)
{
    static bridge_status_t status; /* too big for the stack; only the trial task uses it */
    bridge_state_snapshot(&status);
    return status.wifi_connected;
}

static void trial_task(void *arg)
{
    (void)arg;
    update_trial_t trial = {.started_ms = now_ms()};
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(TRIAL_POLL_MS));
        bool reachable = atomic_load(&s_ready) && wifi_connected();
        update_verdict_t verdict = update_trial_check(&trial, reachable, now_ms());
        if (verdict == UPDATE_TRIAL_KEEP) {
            esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
            if (err == ESP_OK) {
                ESP_LOGI(TAG, "The new firmware works and is kept.");
                break;
            }
            ESP_LOGE(TAG, "Could not keep the new firmware: %s", esp_err_to_name(err));
        } else if (verdict == UPDATE_TRIAL_GO_BACK) {
            ESP_LOGE(TAG, "The new firmware is not reachable. Going back to the one before.");
            esp_ota_mark_app_invalid_rollback_and_reboot();
            ESP_LOGE(TAG, "There is no firmware to go back to.");
            break;
        }
    }
    vTaskDelete(NULL);
}

void updater_watch_trial(void)
{
    if (!on_trial()) {
        return;
    }
    ESP_LOGW(TAG, "New firmware, on trial until it is reachable over Wi-Fi.");
    if (xTaskCreate(trial_task, "trial", TRIAL_STACK_BYTES, NULL, 5, NULL) != pdPASS) {
        esp_ota_mark_app_invalid_rollback_and_reboot();
    }
}

/* ---- Answers ---- */

/* The rest of the request is read and dropped by the web server. */
static esp_err_t answer(httpd_req_t *req, const char *status, const char *text)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, text);
}

static esp_err_t refuse(httpd_req_t *req, const char *status, const char *text)
{
    ESP_LOGW(TAG, "Update refused: %s", text);
    return answer(req, status, text);
}

static esp_err_t get_update(httpd_req_t *req)
{
    if (!atomic_load(&s_ready)) {
        return answer(req, "503 Service Unavailable", "Updates over Wi-Fi are off in this firmware.\n");
    }
    uint8_t random[UPDATE_NONCE_BYTES];
    esp_fill_random(random, sizeof(random));
    update_ticket_issue(&s_ticket, random, now_ms());

    char json[200];
    snprintf(json, sizeof(json), "{\"nonce\":\"%s\",\"running\":\"%s\",\"trial\":%s}\n",
             s_ticket.nonce, s_running, on_trial() ? "true" : "false");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, json);
}

/* ---- Receiving ---- */

/* True if the headers prove that the owner sends this file now. `sha256` is what they promise. */
static bool signed_by_owner(httpd_req_t *req, uint8_t sha256[SHA256_BYTES])
{
    char sha256_hex[UPDATE_SHA256_HEX + 1] = "";
    char signature_hex[2 * MAX_SIGNATURE_BYTES + 1] = "";
    httpd_req_get_hdr_value_str(req, "X-Update-SHA256", sha256_hex, sizeof(sha256_hex));
    httpd_req_get_hdr_value_str(req, "X-Update-Signature", signature_hex, sizeof(signature_hex));

    char text[160];
    size_t text_len = update_ticket_use(&s_ticket, sha256_hex, now_ms(), text, sizeof(text));
    uint8_t signature[MAX_SIGNATURE_BYTES];
    size_t signature_len = update_from_hex(signature_hex, signature, sizeof(signature));
    if (text_len == 0 || signature_len == 0) {
        return false;
    }
    uint8_t digest[SHA256_BYTES];
    return mbedtls_sha256((const uint8_t *)text, text_len, digest, 0) == 0 &&
           mbedtls_pk_verify(&s_key, MBEDTLS_MD_SHA256, digest, sizeof(digest), signature,
                             signature_len) == 0 &&
           update_from_hex(sha256_hex, sha256, SHA256_BYTES) == SHA256_BYTES;
}

/* Writes the request's body to the update slot. NULL = fine, otherwise what went wrong. */
static const char *receive(httpd_req_t *req, esp_ota_handle_t ota, uint8_t *piece,
                           mbedtls_sha256_context *sha)
{
    size_t left = req->content_len;
    int silent = 0;
    while (left > 0) {
        int n = httpd_req_recv(req, (char *)piece, left < PIECE_BYTES ? left : PIECE_BYTES);
        if (n == HTTPD_SOCK_ERR_TIMEOUT && ++silent < MAX_SILENT_READS) {
            continue;
        }
        if (n <= 0) {
            return "The connection was lost.\n";
        }
        silent = 0;
        if (mbedtls_sha256_update(sha, piece, (size_t)n) != 0) {
            return "The file could not be checked.\n";
        }
        esp_err_t err = esp_ota_write(ota, piece, (size_t)n);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Writing failed: %s", esp_err_to_name(err));
            return err == ESP_ERR_OTA_VALIDATE_FAILED ? "This is not a firmware file.\n"
                                                      : "The bridge could not store the file.\n";
        }
        left -= (size_t)n;
    }
    return NULL;
}

static const char *store(httpd_req_t *req, const esp_partition_t *slot,
                         const uint8_t promised[SHA256_BYTES])
{
    uint8_t *piece = malloc(PIECE_BYTES);
    if (piece == NULL) {
        return "The bridge is out of memory.\n";
    }
    esp_ota_handle_t ota;
    esp_err_t err = esp_ota_begin(slot, OTA_WITH_SEQUENTIAL_WRITES, &ota);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not start: %s", esp_err_to_name(err));
        free(piece);
        return "The bridge could not prepare its storage.\n";
    }
    uint8_t received[SHA256_BYTES];
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    const char *problem = receive(req, ota, piece, &sha);
    if (problem == NULL && (mbedtls_sha256_finish(&sha, received) != 0 ||
                            memcmp(received, promised, SHA256_BYTES) != 0)) {
        problem = "The file is not the one that was signed.\n";
    }
    mbedtls_sha256_free(&sha);
    free(piece);
    if (problem != NULL) {
        esp_ota_abort(ota);
        return problem;
    }

    esp_app_desc_t app;
    if (esp_ota_end(ota) != ESP_OK || esp_ota_get_partition_description(slot, &app) != ESP_OK) {
        return "The file is damaged or not made for this chip.\n";
    }
    if (strncmp(app.project_name, esp_app_get_description()->project_name,
                sizeof(app.project_name)) != 0) {
        return "This is firmware for something else.\n";
    }
    err = esp_ota_set_boot_partition(slot);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not switch: %s", esp_err_to_name(err));
        return "The bridge could not switch to the new firmware.\n";
    }
    ESP_LOGI(TAG, "Firmware %s received. Restarting.", app.version);
    return NULL;
}

static esp_err_t post_update(httpd_req_t *req)
{
    if (!atomic_load(&s_ready)) {
        return refuse(req, "503 Service Unavailable", "Updates over Wi-Fi are off in this firmware.\n");
    }
    uint8_t promised[SHA256_BYTES];
    if (!signed_by_owner(req, promised)) {
        return refuse(req, "403 Forbidden", "The signature is wrong or too old.\n");
    }
    const esp_partition_t *slot = esp_ota_get_next_update_partition(NULL);
    if (slot == NULL || req->content_len == 0 || req->content_len > slot->size) {
        return refuse(req, "413 Content Too Large", "The file is empty or too big.\n");
    }
    if (on_trial()) {
        return refuse(req, "409 Conflict", "The last update is still on trial. Try again in a minute.\n");
    }
    if (!usb_channels_hold()) {
        return refuse(req, "409 Conflict", "The printer is busy. Try again when it is done.\n");
    }
    ESP_LOGI(TAG, "Receiving firmware (%u bytes)", (unsigned)req->content_len);
    const char *problem = store(req, slot, promised);
    if (problem != NULL) {
        usb_channels_resume();
        return refuse(req, "422 Unprocessable Content", problem);
    }
    answer(req, "200 OK", "Received. The bridge restarts now.\n");
    vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
    esp_restart();
}

/* ---- Start ---- */

static bool load_key(void)
{
    uint8_t der[MAX_KEY_BYTES];
    size_t len = update_from_hex(BRIDGE_UPDATE_KEY, der, sizeof(der));
    mbedtls_pk_init(&s_key);
    return len > 0 && mbedtls_pk_parse_public_key(&s_key, der, len) == 0 &&
           mbedtls_pk_can_do(&s_key, MBEDTLS_PK_ECDSA);
}

void updater_add_routes(httpd_handle_t server)
{
    static const httpd_uri_t ROUTES[] = {
        {.uri = "/update", .method = HTTP_GET, .handler = get_update},
        {.uri = "/update", .method = HTTP_POST, .handler = post_update},
    };
    for (size_t i = 0; i < sizeof(ROUTES) / sizeof(ROUTES[0]); i++) {
        esp_err_t err = httpd_register_uri_handler(server, &ROUTES[i]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Updates over Wi-Fi are off (%s)", esp_err_to_name(err));
            return;
        }
    }
    uint8_t sha256[SHA256_BYTES];
    if (esp_partition_get_sha256(esp_ota_get_running_partition(), sha256) == ESP_OK) {
        update_to_hex(sha256, sizeof(sha256), s_running);
    }
    if (!load_key()) {
        ESP_LOGW(TAG, "Updates over Wi-Fi are off: this firmware was built without an update key.");
        return;
    }
    atomic_store(&s_ready, true);
    ESP_LOGI(TAG, "Updates over Wi-Fi are on");
}
