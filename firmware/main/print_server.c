#include "print_server.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <sys/poll.h>
#include <unistd.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "http_relay.h"
#include "lwip/sockets.h"
#include "usb_channel.h"

#define PRINT_PORT 631
#define WORKERS 4 /* connections served at the same time; more wait their turn */
#define WORKER_STACK_BYTES 5120
#define ACCEPT_STACK_BYTES 3072
#define TASK_PRIORITY 4
#define SEND_TIMEOUT_S 30
#define GOODBYE_MS 1000
#define LOG_JOB_BYTES 4096 /* smaller requests are status questions, not pages */

static const char *TAG = "print";

static QueueHandle_t s_waiting; /* accepted sockets */

/* One client and the channel it holds, if any. */
typedef struct {
    int sock;
    usb_channel_t *channel;
} client_t;

/* ---- The network side ---- */

static int client_read(void *ctx, uint8_t *buf, size_t size, uint32_t timeout_ms)
{
    client_t *c = ctx;
    struct pollfd fd = {.fd = c->sock, .events = POLLIN};
    int ready = poll(&fd, 1, (int)timeout_ms);
    if (ready == 0) {
        return RELAY_IO_TIMEOUT;
    }
    int n = ready < 0 ? -1 : recv(c->sock, buf, size, 0);
    return n > 0 ? n : RELAY_IO_GONE;
}

static bool client_write(void *ctx, const uint8_t *data, size_t len)
{
    client_t *c = ctx;
    while (len > 0) {
        int n = send(c->sock, data, len, 0);
        if (n <= 0) {
            return false;
        }
        data += n;
        len -= (size_t)n;
    }
    return true;
}

static bool client_alive(void *ctx)
{
    client_t *c = ctx;
    uint8_t byte;
    int n = recv(c->sock, &byte, 1, MSG_PEEK | MSG_DONTWAIT);
    return n > 0 || (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
}

/* ---- The printer side ---- */

static relay_io_result_t printer_claim(void *ctx, uint32_t timeout_ms)
{
    return usb_channel_claim(&((client_t *)ctx)->channel, timeout_ms);
}

static void printer_release(void *ctx, bool clean)
{
    client_t *c = ctx;
    usb_channel_release(c->channel, clean);
    c->channel = NULL;
}

static relay_io_result_t printer_send(void *ctx, const uint8_t *data, size_t len)
{
    return usb_channel_send(((client_t *)ctx)->channel, data, len);
}

static relay_io_result_t printer_sent(void *ctx, uint32_t timeout_ms)
{
    return usb_channel_sent(((client_t *)ctx)->channel, timeout_ms);
}

static int printer_read(void *ctx, uint8_t *buf, size_t size, uint32_t timeout_ms)
{
    return usb_channel_read(((client_t *)ctx)->channel, buf, size, timeout_ms);
}

static bool printer_has_data(void *ctx)
{
    return usb_channel_has_data(((client_t *)ctx)->channel);
}

/* ---- Connections ---- */

static void log_result(const relay_result_t *r)
{
    /* A print queue asks again and again. Saying it once keeps the rest of the log readable. */
    static atomic_bool said_no_printer;
    if (r->outcome == RELAY_DONE) {
        atomic_store(&said_no_printer, false);
    }
    unsigned long long bytes = r->body_bytes;
    switch (r->outcome) {
    case RELAY_DONE:
        if (bytes >= LOG_JOB_BYTES) {
            ESP_LOGI(TAG, "Passed %llu bytes to the printer. It answered HTTP %d.", bytes,
                     r->status);
        }
        break;
    case RELAY_NO_REQUEST:
        break;
    case RELAY_BAD_REQUEST:
        ESP_LOGW(TAG, "Refused a request the bridge could not read.");
        break;
    case RELAY_NO_PRINTER:
        if (!atomic_exchange(&said_no_printer, true)) {
            ESP_LOGW(TAG, "Refused a request: the printer is not connected. "
                          "Further refusals are not logged until a request succeeds.");
        }
        break;
    case RELAY_CLIENT_LEFT:
        ESP_LOGW(TAG, "The sender disconnected before the end (%llu bytes passed).", bytes);
        break;
    case RELAY_PRINTER_FAILED:
        ESP_LOGE(TAG, "The printer stopped answering (%llu bytes passed).", bytes);
        break;
    }
}

static void set_options(int sock)
{
    const int on = 1, idle_s = 30, interval_s = 10, count = 3;
    const struct timeval send_timeout = {.tv_sec = SEND_TIMEOUT_S};
    setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &send_timeout, sizeof(send_timeout));
    /* Notices a computer that vanished without saying goodbye. */
    setsockopt(sock, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on));
    setsockopt(sock, IPPROTO_TCP, TCP_KEEPIDLE, &idle_s, sizeof(idle_s));
    setsockopt(sock, IPPROTO_TCP, TCP_KEEPINTVL, &interval_s, sizeof(interval_s));
    setsockopt(sock, IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof(count));
}

/* Closing with unread data can destroy a reply still on its way, so read a little more first. */
static void say_goodbye(client_t *c, uint8_t *scratch, size_t size)
{
    shutdown(c->sock, SHUT_WR);
    const TickType_t start = xTaskGetTickCount();
    while (xTaskGetTickCount() - start < pdMS_TO_TICKS(GOODBYE_MS) &&
           client_read(c, scratch, size, GOODBYE_MS / 4) != RELAY_IO_GONE) {
    }
    close(c->sock);
}

static void worker_task(void *arg)
{
    relay_t *relay = arg;
    client_t client = {0};
    const relay_io_t io = {
        .ctx = &client,
        .client_read = client_read,
        .client_write = client_write,
        .client_alive = client_alive,
        .printer_claim = printer_claim,
        .printer_release = printer_release,
        .printer_send = printer_send,
        .printer_sent = printer_sent,
        .printer_read = printer_read,
        .printer_has_data = printer_has_data,
    };
    for (;;) {
        xQueueReceive(s_waiting, &client.sock, portMAX_DELAY);
        set_options(client.sock);
        relay_init(relay, &io);
        relay_result_t result;
        do {
            result = relay_one(relay);
            log_result(&result);
        } while (result.keep_open);
        say_goodbye(&client, relay->in, sizeof(relay->in));
    }
}

static int open_port(void)
{
    const int on = 1;
    const struct sockaddr_in address = {
        .sin_family = AF_INET,
        .sin_port = htons(PRINT_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) {
        return -1;
    }
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    if (bind(sock, (const struct sockaddr *)&address, sizeof(address)) != 0 ||
        listen(sock, WORKERS) != 0) {
        close(sock);
        return -1;
    }
    return sock;
}

static void accept_task(void *arg)
{
    int listener = (int)(intptr_t)arg;
    for (;;) {
        int sock = accept(listener, NULL, NULL);
        if (sock < 0) {
            vTaskDelay(pdMS_TO_TICKS(200)); /* out of sockets for the moment */
            continue;
        }
        xQueueSend(s_waiting, &sock, portMAX_DELAY);
    }
}

void print_server_start(void)
{
    int listener = open_port();
    if (listener < 0) {
        ESP_LOGE(TAG, "Printing is off: could not open port %d (errno %d)", PRINT_PORT, errno);
        return;
    }
    s_waiting = xQueueCreate(1, sizeof(int));
    int workers = 0;
    for (int i = 0; s_waiting != NULL && i < WORKERS; i++) {
        relay_t *relay = malloc(sizeof(*relay));
        if (relay != NULL && xTaskCreate(worker_task, "print", WORKER_STACK_BYTES, relay,
                                         TASK_PRIORITY, NULL) == pdPASS) {
            workers++;
        } else {
            free(relay);
        }
    }
    if (workers == 0 || xTaskCreate(accept_task, "print_accept", ACCEPT_STACK_BYTES,
                                    (void *)(intptr_t)listener, TASK_PRIORITY, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Printing is off: not enough memory");
        close(listener);
        return;
    }
    ESP_LOGI(TAG, "Print port ready on port %d", PRINT_PORT);
}
