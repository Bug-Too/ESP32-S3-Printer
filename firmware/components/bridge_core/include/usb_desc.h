/*
 * Reads raw USB descriptors into plain structs.
 *
 * Plain C with no ESP-IDF includes, so it builds and is tested on a PC
 * (see firmware/test_host).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define USB_DESC_MAX_INTERFACES 12 /* each alternate setting is one entry */
#define USB_DESC_MAX_ENDPOINTS 4

typedef struct {
    uint8_t address;          /* bEndpointAddress, bit 7 set = IN */
    uint8_t attributes;       /* bmAttributes, low 2 bits: 2 = bulk */
    uint16_t max_packet_size; /* wMaxPacketSize, low 11 bits only */
} usb_desc_endpoint_t;

typedef struct {
    uint8_t number;
    uint8_t alt_setting;
    uint8_t class_code;
    uint8_t subclass;
    uint8_t protocol;
    uint8_t num_endpoints; /* entries stored in endpoints[] */
    usb_desc_endpoint_t endpoints[USB_DESC_MAX_ENDPOINTS];
} usb_desc_interface_t;

typedef struct {
    uint8_t num_interfaces; /* entries stored in interfaces[] */
    bool truncated;         /* blob malformed or cut short, or more items than fit */
    usb_desc_interface_t interfaces[USB_DESC_MAX_INTERFACES];
} usb_desc_config_t;

/*
 * Parses a configuration descriptor and everything that follows it
 * (interfaces, endpoints, class-specific descriptors).
 *
 * Returns false only when `data` is not a configuration descriptor at all
 * (NULL, len < 9, or bDescriptorType != 2). Otherwise returns true with
 * everything that could be read, and `truncated` set if anything was lost.
 */
bool usb_desc_parse_config(const uint8_t *data, size_t len, usb_desc_config_t *out);

/* Class 7, subclass 1, protocol 4, with at least one bulk IN and one bulk OUT endpoint. */
bool usb_desc_is_ipp_usb(const usb_desc_interface_t *intf);

/* Number of entries in `cfg` for which usb_desc_is_ipp_usb() is true. */
int usb_desc_count_ipp_usb(const usb_desc_config_t *cfg);

/*
 * The separate channels a printer offers for IPP over USB: for each interface
 * number, its first alternate setting that is IPP over USB. An interface can
 * use only one setting at a time, so two settings are still one channel.
 * Writes at most `max` indexes into cfg->interfaces and returns how many.
 */
int usb_desc_find_channels(const usb_desc_config_t *cfg, uint8_t *indexes, int max);

/*
 * Converts a USB string descriptor (bLength, type 3, UTF-16LE text) to UTF-8.
 *
 * Always NUL-terminates when out_size > 0. Never splits a UTF-8 character.
 * Unpaired surrogates become '?'. A malformed descriptor gives an empty string.
 * Returns the number of bytes written, not counting the NUL.
 */
size_t usb_desc_string_to_utf8(const uint8_t *str_desc, size_t len, char *out, size_t out_size);

#ifdef __cplusplus
}
#endif
