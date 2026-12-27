/*
 * The status page on port 80:
 *   /             a small page for people
 *   /status.json  the same facts for programs
 *   /log.txt      the most recent part of the firmware log
 *   /update       firmware updates, see updater.h
 */
#pragma once

/* Needs esp_netif_init(). Returns at once. */
void status_server_start(void);
