#include "wifi_hint.h"

/*
 * Reason numbers from ESP-IDF (wifi_err_reason_t). Written out here so this
 * file needs no ESP-IDF include; firmware/main/wifi_sta.c checks at build
 * time that they still match.
 */
#define REASON_4WAY_HANDSHAKE_TIMEOUT 15
#define REASON_BEACON_TIMEOUT 200
#define REASON_NO_AP_FOUND 201
#define REASON_AUTH_FAIL 202
#define REASON_HANDSHAKE_TIMEOUT 204
#define REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY 210
#define REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD 211
#define REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD 212

wifi_problem_t wifi_problem_from_reason(unsigned reason)
{
    switch (reason) {
    case REASON_NO_AP_FOUND:
        return WIFI_PROBLEM_NAME_NOT_FOUND;
    case REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
        return WIFI_PROBLEM_SECURITY_MISMATCH;
    case REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
        return WIFI_PROBLEM_SIGNAL_TOO_WEAK;
    case REASON_AUTH_FAIL:
    case REASON_4WAY_HANDSHAKE_TIMEOUT:
    case REASON_HANDSHAKE_TIMEOUT:
        return WIFI_PROBLEM_REFUSED;
    case REASON_BEACON_TIMEOUT:
        return WIFI_PROBLEM_SIGNAL_LOST;
    default:
        return WIFI_PROBLEM_OTHER;
    }
}

const char *wifi_problem_text(wifi_problem_t problem)
{
    switch (problem) {
    case WIFI_PROBLEM_NAME_NOT_FOUND:
        return "no Wi-Fi with that name was found. Check the name and the distance; "
               "only 2.4 GHz works. A wrong or missing password can also show up like this";
    case WIFI_PROBLEM_SECURITY_MISMATCH:
        return "the Wi-Fi was found, but its security type does not fit the settings. "
               "Check the password: leave it empty only for a Wi-Fi that has none";
    case WIFI_PROBLEM_SIGNAL_TOO_WEAK:
        return "the Wi-Fi was found, but its signal is too weak here";
    case WIFI_PROBLEM_REFUSED:
        return "the Wi-Fi refused the bridge. Check the password";
    case WIFI_PROBLEM_SIGNAL_LOST:
        return "the Wi-Fi signal was lost";
    case WIFI_PROBLEM_OTHER:
    default:
        return "see the reason number";
    }
}
