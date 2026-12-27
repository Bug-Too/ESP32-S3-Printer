#include "usb_channel.h"

#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "usb/usb_types_ch9.h"

#define MAX_CHANNELS 2     /* the DCP-T220 has two */
#define IN_BUFFER_SIZE 2048 /* a multiple of every bulk packet size (64 and 512) */
#define CLAIM_POLL_MS 50
#define FLUSH_WAIT_MS 2000
#define CONTROL_WAIT_MS 5000
#define RELEASE_TRIES 20

static const char *TAG = "channel";

/* One transfer and the means to wait for it. */
typedef struct {
    usb_transfer_t *transfer;
    SemaphoreHandle_t done;
    volatile bool in_flight; /* the USB host owns the transfer */
} pipe_t;

struct usb_channel {
    uint8_t interface_number;
    uint8_t alt_setting;
    uint8_t out_address;
    uint8_t in_address;

    bool in_use;   /* a print server task has it; protected by s_lock */
    bool claimed;  /* the interface is claimed at the USB host */
    bool ready;    /* claimed, and nothing unfinished on it */

    pipe_t out;
    pipe_t in;
    pipe_t control;
    bool in_started; /* an IN transfer was started and its result not yet looked at */
    size_t in_pos;   /* next unread byte of the last finished IN transfer */
    size_t in_len;
};

static SemaphoreHandle_t s_lock;
static usb_host_client_handle_t s_client;
static usb_device_handle_t s_device; /* NULL = no printer attached */
static volatile bool s_gone;         /* unplugged, but not all channels are given back yet */
static usb_channel_t s_channels[MAX_CHANNELS];
static int s_count;
static bool s_held; /* no new claims; protected by s_lock */

/* ---- Transfers ---- */

static void on_transfer_done(usb_transfer_t *transfer)
{
    pipe_t *pipe = transfer->context;
    pipe->in_flight = false;
    xSemaphoreGive(pipe->done);
}

static void pipe_init(pipe_t *pipe, size_t size)
{
    ESP_ERROR_CHECK(usb_host_transfer_alloc(size, 0, &pipe->transfer));
    pipe->transfer->callback = on_transfer_done;
    pipe->transfer->context = pipe;
    pipe->done = xSemaphoreCreateBinary();
    configASSERT(pipe->done);
}

static bool pipe_submit(pipe_t *pipe, uint8_t address, size_t len)
{
    if (pipe->in_flight || s_gone) {
        return false;
    }
    xSemaphoreTake(pipe->done, 0); /* a signal nobody waited for */
    pipe->transfer->device_handle = s_device;
    pipe->transfer->bEndpointAddress = address;
    pipe->transfer->num_bytes = (int)len;
    pipe->in_flight = true;
    esp_err_t err = address == 0 ? usb_host_transfer_submit_control(s_client, pipe->transfer)
                                 : usb_host_transfer_submit(pipe->transfer);
    if (err != ESP_OK) {
        pipe->in_flight = false;
        ESP_LOGW(TAG, "Could not start a USB transfer: %s", esp_err_to_name(err));
        return false;
    }
    return true;
}

/* Waits for the transfer to end. OK means it ended well. */
static relay_io_result_t pipe_wait(pipe_t *pipe, uint32_t timeout_ms)
{
    if (pipe->in_flight && xSemaphoreTake(pipe->done, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        return RELAY_IO_TIMEOUT;
    }
    if (pipe->in_flight) {
        return RELAY_IO_TIMEOUT;
    }
    return pipe->transfer->status == USB_TRANSFER_STATUS_COMPLETED ? RELAY_IO_OK : RELAY_IO_GONE;
}

/* ---- Opening and closing a channel ---- */

/* Ends the channel's transfers. They are finished by the USB client task shortly after. */
static void cancel_transfers(usb_channel_t *ch)
{
    const uint8_t addresses[] = {ch->out_address, ch->in_address};
    for (size_t i = 0; i < sizeof(addresses); i++) {
        /* Errors only mean that the endpoint had already stopped. */
        usb_host_endpoint_halt(s_device, addresses[i]);
        usb_host_endpoint_flush(s_device, addresses[i]);
    }
}

static bool give_interface_back(usb_channel_t *ch)
{
    if (!ch->claimed) {
        return true;
    }
    if (usb_host_interface_release(s_client, s_device, ch->interface_number) != ESP_OK) {
        return false;
    }
    ch->claimed = false;
    return true;
}

/* Selecting the setting restarts the packet numbering. It does not free a printer that waits for more of a request. */
static bool select_setting(usb_channel_t *ch)
{
    usb_setup_packet_t *setup = (usb_setup_packet_t *)ch->control.transfer->data_buffer;
    if (ch->control.in_flight) {
        return false;
    }
    USB_SETUP_PACKET_INIT_SET_INTERFACE(setup, ch->interface_number, ch->alt_setting);
    if (!pipe_submit(&ch->control, 0, sizeof(*setup))) {
        return false;
    }
    return pipe_wait(&ch->control, CONTROL_WAIT_MS) == RELAY_IO_OK;
}

/* Brings a channel into a known state. Waits for transfers: not for the USB client task. */
static bool reset_channel(usb_channel_t *ch)
{
    ch->ready = false;
    if (ch->claimed) {
        cancel_transfers(ch);
        for (int waited = 0; ch->out.in_flight || ch->in.in_flight; waited += 10) {
            if (waited >= FLUSH_WAIT_MS) {
                ESP_LOGE(TAG, "A USB transfer on interface %d does not end",
                         ch->interface_number);
                return false;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        /* Releasing and claiming again also restarts the packet numbering, as the printer does. */
        for (int tries = 0; !give_interface_back(ch); tries++) {
            /* The USB host counts a transfer as ended slightly after its callback has run. */
            if (tries >= RELEASE_TRIES) {
                ESP_LOGE(TAG, "Interface %d could not be released", ch->interface_number);
                return false;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
    ch->in_started = false;
    ch->in_pos = ch->in_len = 0;
    if (s_gone) {
        return false;
    }
    esp_err_t err =
        usb_host_interface_claim(s_client, s_device, ch->interface_number, ch->alt_setting);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Interface %d could not be claimed: %s", ch->interface_number,
                 esp_err_to_name(err));
        return false;
    }
    ch->claimed = true;
    if (!select_setting(ch)) {
        ESP_LOGE(TAG, "The printer did not accept interface %d, setting %d", ch->interface_number,
                 ch->alt_setting);
        return false;
    }
    ch->ready = true;
    return true;
}

/* ---- For the USB client task ---- */

void usb_channels_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    configASSERT(s_lock);
    for (int i = 0; i < MAX_CHANNELS; i++) {
        pipe_init(&s_channels[i].out, RELAY_BUFFER_SIZE);
        pipe_init(&s_channels[i].in, IN_BUFFER_SIZE);
        pipe_init(&s_channels[i].control, sizeof(usb_setup_packet_t));
    }
}

int usb_channels_attach(usb_host_client_handle_t client, usb_device_handle_t device,
                        const usb_desc_config_t *config)
{
    uint8_t found[MAX_CHANNELS];
    int count = usb_desc_find_channels(config, found, MAX_CHANNELS);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < count; i++) {
        const usb_desc_interface_t *intf = &config->interfaces[found[i]];
        usb_channel_t *ch = &s_channels[i];
        ch->interface_number = intf->number;
        ch->alt_setting = intf->alt_setting;
        ch->out_address = ch->in_address = 0;
        for (int e = 0; e < intf->num_endpoints; e++) {
            const usb_desc_endpoint_t *ep = &intf->endpoints[e];
            if ((ep->attributes & 0x03) != 2) {
                continue;
            }
            uint8_t *address = (ep->address & 0x80) ? &ch->in_address : &ch->out_address;
            if (*address == 0) {
                *address = ep->address;
            }
        }
        ch->in_use = ch->claimed = ch->ready = ch->in_started = false;
        ch->in_pos = ch->in_len = 0;
    }
    s_client = client;
    s_device = device;
    s_count = count;
    s_gone = false;
    xSemaphoreGive(s_lock);
    return count;
}

void usb_channels_detach(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_gone = true;
    xSemaphoreGive(s_lock);
}

bool usb_channels_detached(void)
{
    bool all = true;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        usb_channel_t *ch = &s_channels[i];
        if (ch->in_use) {
            /* Its task notices by itself: every wait is short, and new transfers are refused. */
            all = false;
            continue;
        }
        if (ch->claimed && (ch->out.in_flight || ch->in.in_flight)) {
            cancel_transfers(ch);
        }
        if (ch->out.in_flight || ch->in.in_flight || ch->control.in_flight ||
            !give_interface_back(ch)) {
            all = false;
        }
    }
    if (all) {
        s_count = 0;
        s_device = NULL;
    }
    xSemaphoreGive(s_lock);
    return all;
}

/* ---- For the print server's tasks ---- */

static void set_free(usb_channel_t *ch)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    ch->in_use = false;
    xSemaphoreGive(s_lock);
}

relay_io_result_t usb_channel_claim(usb_channel_t **out, uint32_t timeout_ms)
{
    usb_channel_t *ch = NULL;
    for (uint32_t waited = 0; ch == NULL; waited += CLAIM_POLL_MS) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        bool usable = s_count > 0 && !s_gone;
        for (int i = 0; usable && !s_held && ch == NULL && i < s_count; i++) {
            if (!s_channels[i].in_use) {
                ch = &s_channels[i];
                ch->in_use = true;
            }
        }
        xSemaphoreGive(s_lock);
        if (!usable) {
            return RELAY_IO_GONE;
        }
        if (ch == NULL) {
            if (waited >= timeout_ms) {
                return RELAY_IO_TIMEOUT;
            }
            vTaskDelay(pdMS_TO_TICKS(CLAIM_POLL_MS));
        }
    }
    if (!ch->ready && !reset_channel(ch)) {
        set_free(ch);
        return RELAY_IO_GONE;
    }
    *out = ch;
    return RELAY_IO_OK;
}

void usb_channel_release(usb_channel_t *ch, bool clean)
{
    if (!clean && !s_gone) {
        ESP_LOGW(TAG, "Resetting the printer's interface %d after an unfinished request",
                 ch->interface_number);
        reset_channel(ch); /* if this fails, the next claim tries again */
    }
    if (ch->ready && !s_gone) {
        /* Keep listening while idle, so that bytes nobody asked for are noticed at the next claim. */
        usb_channel_has_data(ch);
    }
    set_free(ch);
}

bool usb_channels_hold(void)
{
    bool idle = true;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        idle = idle && !s_channels[i].in_use;
    }
    s_held = s_held || idle;
    xSemaphoreGive(s_lock);
    return idle;
}

void usb_channels_resume(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_held = false;
    xSemaphoreGive(s_lock);
}

relay_io_result_t usb_channel_send(usb_channel_t *ch, const uint8_t *data, size_t len)
{
    if (len > RELAY_BUFFER_SIZE || ch->out.in_flight) {
        return RELAY_IO_GONE;
    }
    memcpy(ch->out.transfer->data_buffer, data, len);
    return pipe_submit(&ch->out, ch->out_address, len) ? RELAY_IO_OK : RELAY_IO_GONE;
}

relay_io_result_t usb_channel_sent(usb_channel_t *ch, uint32_t timeout_ms)
{
    relay_io_result_t result = pipe_wait(&ch->out, timeout_ms);
    return result == RELAY_IO_TIMEOUT && s_gone ? RELAY_IO_GONE : result;
}

/* Makes sure there is unread data, or a transfer under way to fetch it. */
static relay_io_result_t fetch(usb_channel_t *ch, uint32_t timeout_ms)
{
    if (ch->in_pos < ch->in_len) {
        return RELAY_IO_OK;
    }
    if (!ch->in_started) {
        if (!pipe_submit(&ch->in, ch->in_address, IN_BUFFER_SIZE)) {
            return RELAY_IO_GONE;
        }
        ch->in_started = true;
    }
    relay_io_result_t result = pipe_wait(&ch->in, timeout_ms);
    if (result == RELAY_IO_OK) {
        ch->in_started = false;
        ch->in_pos = 0;
        ch->in_len = (size_t)ch->in.transfer->actual_num_bytes;
        return ch->in_len > 0 ? RELAY_IO_OK : RELAY_IO_TIMEOUT; /* empty packets are normal */
    }
    return result == RELAY_IO_TIMEOUT && s_gone ? RELAY_IO_GONE : result;
}

int usb_channel_read(usb_channel_t *ch, uint8_t *buf, size_t size, uint32_t timeout_ms)
{
    relay_io_result_t result = fetch(ch, timeout_ms);
    if (result != RELAY_IO_OK) {
        return result;
    }
    size_t n = ch->in_len - ch->in_pos;
    if (n > size) {
        n = size;
    }
    memcpy(buf, ch->in.transfer->data_buffer + ch->in_pos, n);
    ch->in_pos += n;
    if (ch->in_pos == ch->in_len) {
        ch->in_pos = ch->in_len = 0;
    }
    return (int)n;
}

bool usb_channel_has_data(usb_channel_t *ch)
{
    return fetch(ch, 0) == RELAY_IO_OK;
}
