#include "usb_printer.h"

#include <string.h>

#include "bridge_state.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "usb/usb_host.h"
#include "usb_channel.h"
#include "usb_desc.h"

#define HOST_LIB_TASK_PRIORITY 2
#define CLIENT_TASK_PRIORITY 3
#define TASK_STACK_BYTES 4096
#define CLOSING_POLL_MS 100

static const char *TAG = "usb";

/*
 * Everything below is touched only by the client task. The event callback
 * runs inside usb_host_client_handle_events(), which that task calls.
 */
static usb_host_client_handle_t s_client;
static usb_device_handle_t s_device; /* the one device being described, or NULL */
static uint8_t s_new_address;        /* a device waiting to be opened, 0 = none */
static bool s_device_gone;           /* s_device was unplugged and must be closed */

/* Too big for the task stack. */
static bridge_status_t s_found;

static void on_client_event(const usb_host_client_event_msg_t *event, void *arg)
{
    (void)arg;
    switch (event->event) {
    case USB_HOST_CLIENT_EVENT_NEW_DEV: {
        /* A device that is on its way out (s_device_gone) does not count as in use. */
        bool in_use = (s_device != NULL && !s_device_gone) || s_new_address != 0;
        if (in_use) {
            ESP_LOGW(TAG, "A second USB device appeared (address %d). Ignored: the bridge "
                          "uses only the first one.",
                     event->new_dev.address);
        } else {
            s_new_address = event->new_dev.address;
        }
        break;
    }
    case USB_HOST_CLIENT_EVENT_DEV_GONE:
        if (event->dev_gone.dev_hdl == s_device) {
            s_device_gone = true;
        }
        break;
    default:
        break;
    }
}

static uint8_t speed_code(usb_speed_t speed)
{
    switch (speed) {
    case USB_SPEED_LOW:
        return 0;
    case USB_SPEED_FULL:
        return 1;
    case USB_SPEED_HIGH:
        return 2;
    default:
        return 0xFF; /* shown as "unknown" */
    }
}

static const char *speed_text(uint8_t code)
{
    static const char *const NAMES[] = {"low", "full", "high"};
    return code < 3 ? NAMES[code] : "unknown";
}

static void copy_string(const usb_str_desc_t *descriptor, char *out, size_t out_size)
{
    out[0] = '\0';
    if (descriptor != NULL) {
        /* The text follows the two header bytes, so read the descriptor as plain bytes. */
        usb_desc_string_to_utf8((const uint8_t *)descriptor, descriptor->bLength, out, out_size);
    }
}

static void close_device(void)
{
    if (s_device != NULL) {
        esp_err_t err = usb_host_device_close(s_client, s_device);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Closing the USB device failed: %s", esp_err_to_name(err));
        }
        s_device = NULL;
    }
}

static void open_and_describe(uint8_t address)
{
    esp_err_t err = usb_host_device_open(s_client, address, &s_device);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "A USB device appeared but could not be opened: %s", esp_err_to_name(err));
        s_device = NULL;
        return;
    }

    memset(&s_found, 0, sizeof(s_found));
    s_found.usb_speed = 0xFF;

    usb_device_info_t info;
    err = usb_host_device_info(s_device, &info);
    if (err == ESP_OK) {
        s_found.usb_speed = speed_code(info.speed);
        copy_string(info.str_desc_manufacturer, s_found.manufacturer, sizeof(s_found.manufacturer));
        copy_string(info.str_desc_product, s_found.product, sizeof(s_found.product));
        copy_string(info.str_desc_serial_num, s_found.serial, sizeof(s_found.serial));
    } else {
        ESP_LOGW(TAG, "Could not read the device's name: %s", esp_err_to_name(err));
    }

    const usb_device_desc_t *device_desc;
    err = usb_host_get_device_descriptor(s_device, &device_desc);
    if (err == ESP_OK) {
        s_found.vid = device_desc->idVendor;
        s_found.pid = device_desc->idProduct;
        s_found.num_configurations = device_desc->bNumConfigurations;
        _Static_assert(sizeof(*device_desc) == BRIDGE_STATUS_RAW_DEVICE_MAX,
                       "the status record keeps the whole device descriptor");
        memcpy(s_found.raw_device, (const uint8_t *)device_desc, BRIDGE_STATUS_RAW_DEVICE_MAX);
        s_found.raw_device_len = BRIDGE_STATUS_RAW_DEVICE_MAX;
    } else {
        ESP_LOGW(TAG, "Could not read the device's USB ID: %s", esp_err_to_name(err));
    }

    const usb_config_desc_t *config_desc;
    err = usb_host_get_active_config_descriptor(s_device, &config_desc);
    if (err == ESP_OK) {
        /* The interfaces and endpoints follow the 9-byte header: wTotalLength bytes in all. */
        const uint8_t *raw = (const uint8_t *)config_desc;
        size_t total = config_desc->wTotalLength;
        size_t kept = total < BRIDGE_STATUS_RAW_CONFIG_MAX ? total : BRIDGE_STATUS_RAW_CONFIG_MAX;
        memcpy(s_found.raw_config, raw, kept);
        s_found.raw_config_len = (uint16_t)kept;
        if (!usb_desc_parse_config(raw, total, &s_found.config)) {
            s_found.config.truncated = true;
        }
        if (kept < total) {
            ESP_LOGW(TAG, "The device's description is %u bytes; only the first %u are kept "
                          "for the status page.",
                     (unsigned)total, (unsigned)kept);
        }
    } else {
        ESP_LOGW(TAG, "Could not read the device's interface list: %s", esp_err_to_name(err));
        s_found.config.truncated = true;
    }

    bridge_state_set_printer(&s_found);

    int ipp_usb_count = usb_desc_count_ipp_usb(&s_found.config);
    ESP_LOGI(TAG, "USB device found: %04x:%04x \"%s\" \"%s\", %s speed, %d interface(s). "
                  "IPP over USB: %s",
             s_found.vid, s_found.pid, s_found.manufacturer, s_found.product,
             speed_text(s_found.usb_speed), s_found.config.num_interfaces,
             ipp_usb_count > 0 ? "yes" : "no");
    if (usb_channels_attach(s_client, s_device, &s_found.config) > 0) {
        ESP_LOGI(TAG, "Ready to print");
    }
    if (s_found.config.truncated) {
        ESP_LOGW(TAG, "The device's interface list could not be read completely.");
    }
    if (s_found.num_configurations > 1) {
        ESP_LOGW(TAG, "The device has %u configurations and only the active one was read. "
                      "The others may offer different interfaces.",
                 (unsigned)s_found.num_configurations);
    }
}

static void client_task(void *arg)
{
    (void)arg;
    const usb_host_client_config_t client_config = {
        .is_synchronous = false,
        .max_num_event_msg = 5,
        .async = {
            .client_event_callback = on_client_event,
            .callback_arg = NULL,
        },
    };
    esp_err_t err = usb_host_client_register(&client_config, &s_client);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "USB is off: could not register with the USB host (%s)", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "Waiting for a USB device");

    bool closing = false; /* unplugged, waiting for the print server to let go */
    for (;;) {
        usb_host_client_handle_events(s_client,
                                      closing ? pdMS_TO_TICKS(CLOSING_POLL_MS) : portMAX_DELAY);

        if (s_device_gone && !closing) {
            closing = true;
            usb_channels_detach();
            bridge_state_clear_printer();
            ESP_LOGW(TAG, "USB device removed");
        }
        if (closing && usb_channels_detached()) {
            close_device();
            closing = false;
            s_device_gone = false;
        }
        if (s_new_address != 0 && s_device == NULL) {
            uint8_t address = s_new_address;
            s_new_address = 0;
            open_and_describe(address);
        }
    }
}

static void host_lib_task(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t event_flags;
        /* Runs the USB host's own housekeeping. The flags only matter when shutting USB down. */
        usb_host_lib_handle_events(portMAX_DELAY, &event_flags);
    }
}

void usb_printer_start(void)
{
    const usb_host_config_t host_config = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
    };
    esp_err_t err = usb_host_install(&host_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "USB is off: could not start the USB host (%s)", esp_err_to_name(err));
        return;
    }

    usb_channels_init();
    if (xTaskCreate(host_lib_task, "usb_host", TASK_STACK_BYTES, NULL, HOST_LIB_TASK_PRIORITY,
                    NULL) != pdPASS ||
        xTaskCreate(client_task, "usb_client", TASK_STACK_BYTES, NULL, CLIENT_TASK_PRIORITY,
                    NULL) != pdPASS) {
        ESP_LOGE(TAG, "USB is off: not enough memory for the USB tasks");
    }
}
