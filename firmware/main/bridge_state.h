/*
 * The one shared status record of the bridge, behind a mutex.
 * Every other file reads and changes it only through these functions.
 */
#pragma once

#include <stdbool.h>

#include "bridge_status.h"

void bridge_state_init(void);

/* `ip` may be NULL. It is ignored when `connected` is false. */
void bridge_state_set_wifi(bool connected, const char *ip);

/* Copies the USB fields (vid to raw_config) and marks the printer as connected. */
void bridge_state_set_printer(const bridge_status_t *printer_fields);

void bridge_state_clear_printer(void);

/* Copies the record and fills in uptime_s and rssi as they are right now. */
void bridge_state_snapshot(bridge_status_t *out);
