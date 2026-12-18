/*
 * Joins the Wi-Fi named in the build settings and keeps trying forever.
 * Also announces the bridge as <name>.local.
 */
#pragma once

/* Needs esp_netif_init() and the default event loop. Returns at once; never blocks. */
void wifi_sta_start(void);
