#include "bridge_status.h"

#include <stdio.h>
#include <string.h>

/*
 * Bounded writer. Every byte of output goes through w_char(), so truncation
 * and the "needed" length are decided in exactly one place.
 */
typedef struct {
    char *buf;
    size_t size;
    size_t needed;
} writer_t;

static void w_char(writer_t *w, char c)
{
    if (w->needed + 1 < w->size) {
        w->buf[w->needed] = c;
    }
    w->needed++;
}

static void w_raw(writer_t *w, const char *s)
{
    while (*s) {
        w_char(w, *s++);
    }
}

static void w_uint(writer_t *w, unsigned long value)
{
    char tmp[24];
    snprintf(tmp, sizeof(tmp), "%lu", value);
    w_raw(w, tmp);
}

static void w_int(writer_t *w, long value)
{
    char tmp[24];
    snprintf(tmp, sizeof(tmp), "%ld", value);
    w_raw(w, tmp);
}

static void w_hex(writer_t *w, unsigned value, int digits)
{
    static const char HEX[] = "0123456789abcdef";
    for (int shift = (digits - 1) * 4; shift >= 0; shift -= 4) {
        w_char(w, HEX[(value >> shift) & 0xF]);
    }
}

static void w_bool(writer_t *w, bool value)
{
    w_raw(w, value ? "true" : "false");
}

/* Writes a quoted JSON string from a char field that may lack a terminating NUL. */
static void w_string(writer_t *w, const char *field, size_t field_size)
{
    w_char(w, '"');
    for (size_t i = 0; i < field_size && field[i] != '\0'; i++) {
        unsigned char c = (unsigned char)field[i];
        switch (c) {
        case '"':
            w_raw(w, "\\\"");
            break;
        case '\\':
            w_raw(w, "\\\\");
            break;
        case '\n':
            w_raw(w, "\\n");
            break;
        case '\r':
            w_raw(w, "\\r");
            break;
        case '\t':
            w_raw(w, "\\t");
            break;
        default:
            if (c < 0x20) {
                w_raw(w, "\\u00");
                w_hex(w, c, 2);
            } else {
                w_char(w, (char)c); /* includes UTF-8 bytes, passed through */
            }
        }
    }
    w_char(w, '"');
}

#define W_FIELD(w, field) w_string((w), (field), sizeof(field))

static const char *speed_name(uint8_t speed)
{
    switch (speed) {
    case 0:
        return "low";
    case 1:
        return "full";
    case 2:
        return "high";
    default:
        return "unknown";
    }
}

static const char *endpoint_type_name(uint8_t attributes)
{
    switch (attributes & 0x03) {
    case 0:
        return "control";
    case 1:
        return "isochronous";
    case 2:
        return "bulk";
    default:
        return "interrupt";
    }
}

static void w_endpoint(writer_t *w, const usb_desc_endpoint_t *ep)
{
    w_raw(w, "{\"address\":\"");
    w_hex(w, ep->address, 2);
    w_raw(w, "\",\"direction\":\"");
    w_raw(w, (ep->address & 0x80) ? "in" : "out");
    w_raw(w, "\",\"type\":\"");
    w_raw(w, endpoint_type_name(ep->attributes));
    w_raw(w, "\",\"max_packet\":");
    w_uint(w, ep->max_packet_size);
    w_char(w, '}');
}

static void w_interface(writer_t *w, const usb_desc_interface_t *intf)
{
    w_raw(w, "{\"number\":");
    w_uint(w, intf->number);
    w_raw(w, ",\"alt\":");
    w_uint(w, intf->alt_setting);
    w_raw(w, ",\"class\":");
    w_uint(w, intf->class_code);
    w_raw(w, ",\"subclass\":");
    w_uint(w, intf->subclass);
    w_raw(w, ",\"protocol\":");
    w_uint(w, intf->protocol);
    w_raw(w, ",\"ipp_usb\":");
    w_bool(w, usb_desc_is_ipp_usb(intf));
    w_raw(w, ",\"endpoints\":[");
    uint8_t count = intf->num_endpoints;
    if (count > USB_DESC_MAX_ENDPOINTS) {
        count = USB_DESC_MAX_ENDPOINTS;
    }
    for (uint8_t i = 0; i < count; i++) {
        if (i > 0) {
            w_char(w, ',');
        }
        w_endpoint(w, &intf->endpoints[i]);
    }
    w_raw(w, "]}");
}

static void w_printer(writer_t *w, const bridge_status_t *st)
{
    if (!st->printer_connected) {
        w_raw(w, "{\"connected\":false}");
        return;
    }

    int ipp_count = usb_desc_count_ipp_usb(&st->config);

    w_raw(w, "{\"connected\":true,\"vid\":\"");
    w_hex(w, st->vid, 4);
    w_raw(w, "\",\"pid\":\"");
    w_hex(w, st->pid, 4);
    w_raw(w, "\",\"speed\":\"");
    w_raw(w, speed_name(st->usb_speed));
    w_raw(w, "\",\"manufacturer\":");
    W_FIELD(w, st->manufacturer);
    w_raw(w, ",\"product\":");
    W_FIELD(w, st->product);
    w_raw(w, ",\"serial\":");
    W_FIELD(w, st->serial);
    w_raw(w, ",\"configurations\":");
    w_uint(w, st->num_configurations);
    w_raw(w, ",\"ipp_usb\":");
    w_bool(w, ipp_count > 0);
    w_raw(w, ",\"ipp_usb_interfaces\":");
    w_int(w, ipp_count);
    w_raw(w, ",\"descriptor_truncated\":");
    w_bool(w, st->config.truncated);

    w_raw(w, ",\"device_descriptor_hex\":\"");
    size_t device_len = st->raw_device_len;
    if (device_len > BRIDGE_STATUS_RAW_DEVICE_MAX) {
        device_len = BRIDGE_STATUS_RAW_DEVICE_MAX;
    }
    for (size_t i = 0; i < device_len; i++) {
        w_hex(w, st->raw_device[i], 2);
    }
    w_char(w, '"');

    w_raw(w, ",\"descriptor_hex\":\"");
    size_t raw_len = st->raw_config_len;
    if (raw_len > BRIDGE_STATUS_RAW_CONFIG_MAX) {
        raw_len = BRIDGE_STATUS_RAW_CONFIG_MAX;
    }
    for (size_t i = 0; i < raw_len; i++) {
        w_hex(w, st->raw_config[i], 2);
    }
    w_char(w, '"');

    w_raw(w, ",\"interfaces\":[");
    uint8_t count = st->config.num_interfaces;
    if (count > USB_DESC_MAX_INTERFACES) {
        count = USB_DESC_MAX_INTERFACES;
    }
    for (uint8_t i = 0; i < count; i++) {
        if (i > 0) {
            w_char(w, ',');
        }
        w_interface(w, &st->config.interfaces[i]);
    }
    w_raw(w, "]}");
}

size_t bridge_status_to_json(const bridge_status_t *st, char *buf, size_t buf_size)
{
    writer_t w = {.buf = buf, .size = buf ? buf_size : 0, .needed = 0};

    w_raw(&w, "{\"firmware\":");
    W_FIELD(&w, st->firmware_version);
    w_raw(&w, ",\"uptime_s\":");
    w_uint(&w, st->uptime_s);

    w_raw(&w, ",\"wifi\":");
    if (st->wifi_connected) {
        w_raw(&w, "{\"connected\":true,\"ip\":");
        W_FIELD(&w, st->ip);
        w_raw(&w, ",\"rssi\":");
        w_int(&w, st->rssi);
        w_char(&w, '}');
    } else {
        w_raw(&w, "{\"connected\":false}");
    }

    w_raw(&w, ",\"printer\":");
    w_printer(&w, st);
    w_char(&w, '}');

    if (w.size > 0) {
        size_t end = w.needed < w.size ? w.needed : w.size - 1;
        w.buf[end] = '\0';
    }
    return w.needed;
}
