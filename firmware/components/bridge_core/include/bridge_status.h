/*
 * The bridge's status record and its JSON form (served at /status.json).
 *
 * Plain C with no ESP-IDF includes, so it builds and is tested on a PC
 * (see firmware/test_host).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "usb_desc.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BRIDGE_STATUS_RAW_CONFIG_MAX 512

typedef struct {
    char firmware_version[32];
    uint32_t uptime_s;

    bool wifi_connected;
    char ip[16];
    int rssi; /* dBm; meaningful only when wifi_connected */

    bool printer_connected;
    uint16_t vid;
    uint16_t pid;
    uint8_t usb_speed;     /* 0 low, 1 full, 2 high */
    char manufacturer[64]; /* UTF-8 */
    char product[64];      /* UTF-8 */
    char serial[64];       /* UTF-8 */
    usb_desc_config_t config;
    uint16_t raw_config_len;                          /* bytes stored in raw_config */
    uint8_t raw_config[BRIDGE_STATUS_RAW_CONFIG_MAX]; /* configuration descriptor as received */
} bridge_status_t;

/*
 * Renders `st` as JSON.
 *
 * Works like snprintf: returns the length the full JSON needs (without the
 * NUL) and writes at most buf_size - 1 bytes plus a NUL. `buf` may be NULL
 * when buf_size is 0, which is how a caller asks for the size first.
 */
size_t bridge_status_to_json(const bridge_status_t *st, char *buf, size_t buf_size);

#ifdef __cplusplus
}
#endif
