#include "usb_desc.h"

#include <string.h>

#define DESC_TYPE_CONFIG 2
#define DESC_TYPE_STRING 3
#define DESC_TYPE_INTERFACE 4
#define DESC_TYPE_ENDPOINT 5

#define CONFIG_DESC_LEN 9
#define INTERFACE_DESC_LEN 9
#define ENDPOINT_DESC_LEN 7

#define CLASS_PRINTER 7
#define SUBCLASS_PRINTER 1
#define PROTOCOL_IPP_USB 4

#define EP_DIR_IN 0x80
#define EP_TYPE_MASK 0x03
#define EP_TYPE_BULK 2

bool usb_desc_parse_config(const uint8_t *data, size_t len, usb_desc_config_t *out)
{
    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof(*out));

    if (data == NULL || len < CONFIG_DESC_LEN) {
        return false;
    }
    if (data[0] < CONFIG_DESC_LEN || data[1] != DESC_TYPE_CONFIG) {
        return false;
    }

    /* Parse up to wTotalLength, but never past the bytes we were given. */
    size_t total = (size_t)data[2] | ((size_t)data[3] << 8);
    size_t end = total;
    if (total > len) {
        end = len;
        out->truncated = true;
    }

    /* Endpoints attach to this entry. NULL when there is no interface yet,
     * or when the current interface did not fit in the table. */
    usb_desc_interface_t *current = NULL;

    size_t pos = data[0];
    if (pos > end) {
        out->truncated = true;
        return true;
    }

    while (pos < end) {
        size_t remaining = end - pos;
        if (remaining < 2) {
            out->truncated = true;
            break;
        }
        size_t desc_len = data[pos];
        uint8_t desc_type = data[pos + 1];
        if (desc_len < 2 || desc_len > remaining) {
            out->truncated = true;
            break;
        }

        if (desc_type == DESC_TYPE_INTERFACE) {
            if (desc_len < INTERFACE_DESC_LEN) {
                out->truncated = true;
                break;
            }
            if (out->num_interfaces >= USB_DESC_MAX_INTERFACES) {
                out->truncated = true;
                current = NULL;
            } else {
                current = &out->interfaces[out->num_interfaces++];
                current->number = data[pos + 2];
                current->alt_setting = data[pos + 3];
                current->class_code = data[pos + 5];
                current->subclass = data[pos + 6];
                current->protocol = data[pos + 7];
                current->num_endpoints = 0;
            }
        } else if (desc_type == DESC_TYPE_ENDPOINT) {
            if (desc_len < ENDPOINT_DESC_LEN) {
                out->truncated = true;
                break;
            }
            if (current == NULL || current->num_endpoints >= USB_DESC_MAX_ENDPOINTS) {
                out->truncated = true;
            } else {
                usb_desc_endpoint_t *ep = &current->endpoints[current->num_endpoints++];
                ep->address = data[pos + 2];
                ep->attributes = data[pos + 3];
                ep->max_packet_size =
                    (uint16_t)(((uint16_t)data[pos + 4] | ((uint16_t)data[pos + 5] << 8)) & 0x07FF);
            }
        }
        /* Any other descriptor type is skipped. */

        pos += desc_len;
    }

    return true;
}

bool usb_desc_is_ipp_usb(const usb_desc_interface_t *intf)
{
    if (intf == NULL) {
        return false;
    }
    if (intf->class_code != CLASS_PRINTER || intf->subclass != SUBCLASS_PRINTER ||
        intf->protocol != PROTOCOL_IPP_USB) {
        return false;
    }

    bool bulk_in = false;
    bool bulk_out = false;
    for (uint8_t i = 0; i < intf->num_endpoints && i < USB_DESC_MAX_ENDPOINTS; i++) {
        const usb_desc_endpoint_t *ep = &intf->endpoints[i];
        if ((ep->attributes & EP_TYPE_MASK) != EP_TYPE_BULK) {
            continue;
        }
        if (ep->address & EP_DIR_IN) {
            bulk_in = true;
        } else {
            bulk_out = true;
        }
    }
    return bulk_in && bulk_out;
}

int usb_desc_count_ipp_usb(const usb_desc_config_t *cfg)
{
    if (cfg == NULL) {
        return 0;
    }
    int count = 0;
    for (uint8_t i = 0; i < cfg->num_interfaces && i < USB_DESC_MAX_INTERFACES; i++) {
        if (usb_desc_is_ipp_usb(&cfg->interfaces[i])) {
            count++;
        }
    }
    return count;
}

/* Encodes one code point as UTF-8. Returns the number of bytes written (1 to 4). */
static size_t utf8_encode(uint32_t cp, char *out)
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

size_t usb_desc_string_to_utf8(const uint8_t *str_desc, size_t len, char *out, size_t out_size)
{
    if (out == NULL || out_size == 0) {
        return 0;
    }
    out[0] = '\0';

    if (str_desc == NULL || len < 2) {
        return 0;
    }
    size_t desc_len = str_desc[0];
    if (desc_len < 2 || desc_len > len || str_desc[1] != DESC_TYPE_STRING || (desc_len & 1)) {
        return 0;
    }

    size_t written = 0;
    for (size_t i = 2; i + 1 < desc_len; i += 2) {
        uint32_t cp = (uint32_t)str_desc[i] | ((uint32_t)str_desc[i + 1] << 8);

        if (cp >= 0xD800 && cp <= 0xDBFF) {
            /* High surrogate: valid only when a low surrogate follows. */
            uint32_t low = 0;
            if (i + 3 < desc_len) {
                low = (uint32_t)str_desc[i + 2] | ((uint32_t)str_desc[i + 3] << 8);
            }
            if (low >= 0xDC00 && low <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                i += 2;
            } else {
                cp = '?';
            }
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            cp = '?';
        }

        if (cp == 0) {
            break;
        }

        char encoded[4];
        size_t encoded_len = utf8_encode(cp, encoded);
        if (written + encoded_len + 1 > out_size) {
            break;
        }
        memcpy(out + written, encoded, encoded_len);
        written += encoded_len;
    }

    out[written] = '\0';
    return written;
}

int usb_desc_find_channels(const usb_desc_config_t *cfg, uint8_t *indexes, int max)
{
    int found = 0;
    for (uint8_t i = 0; i < cfg->num_interfaces && found < max; i++) {
        bool taken = false;
        for (int j = 0; j < found; j++) {
            taken = taken || cfg->interfaces[indexes[j]].number == cfg->interfaces[i].number;
        }
        if (!taken && usb_desc_is_ipp_usb(&cfg->interfaces[i])) {
            indexes[found++] = i;
        }
    }
    return found;
}
