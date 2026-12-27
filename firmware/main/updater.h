/*
 * Firmware updates over Wi-Fi, sent by firmware/update.sh:
 *   GET /update   a number to sign, and which firmware is running
 *   POST /update  the signed firmware file
 *
 * New firmware runs on trial first. Unless it joins Wi-Fi and could take
 * another update, the bridge goes back to the firmware it had. A crash or a
 * power cut during the trial does the same.
 */
#pragma once

#include "esp_http_server.h"

/* Call first thing: it also has to catch new firmware that gets stuck while starting. */
void updater_watch_trial(void);

/* The server's task needs UPDATER_STACK_BYTES of stack. */
void updater_add_routes(httpd_handle_t server);

#define UPDATER_STACK_BYTES 8192
