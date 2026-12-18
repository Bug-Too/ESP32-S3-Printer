/*
 * Turns the reason number the Wi-Fi library gives for a failed or lost
 * connection into advice for the owner.
 *
 * Plain C with no ESP-IDF includes, so it builds and is tested on a PC
 * (see firmware/test_host).
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    WIFI_PROBLEM_NAME_NOT_FOUND,    /* no network with that name was seen */
    WIFI_PROBLEM_SECURITY_MISMATCH, /* seen, but its security does not fit the settings */
    WIFI_PROBLEM_SIGNAL_TOO_WEAK,   /* seen, but too weak to use */
    WIFI_PROBLEM_REFUSED,           /* the network turned the bridge away */
    WIFI_PROBLEM_SIGNAL_LOST,       /* was connected, then the signal went */
    WIFI_PROBLEM_OTHER,
} wifi_problem_t;

/* `reason` is the number ESP-IDF reports in WIFI_EVENT_STA_DISCONNECTED. */
wifi_problem_t wifi_problem_from_reason(unsigned reason);

/* A short phrase that fits after "Wi-Fi is not connected: ". Never NULL. */
const char *wifi_problem_text(wifi_problem_t problem);

#ifdef __cplusplus
}
#endif
