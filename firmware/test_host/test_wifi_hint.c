/* Host tests for wifi_hint.c: what the log tells the owner when Wi-Fi does not connect. */
#include "check.h"
#include "wifi_hint.h"

/* Reason numbers as ESP-IDF reports them (esp_wifi_types_generic.h, wifi_err_reason_t). */
enum {
    REASON_4WAY_HANDSHAKE_TIMEOUT = 15,
    REASON_BEACON_TIMEOUT = 200,
    REASON_NO_AP_FOUND = 201,
    REASON_AUTH_FAIL = 202,
    REASON_HANDSHAKE_TIMEOUT = 204,
    REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY = 210,
    REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD = 211,
    REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD = 212,
};

static void name_not_found(void)
{
    CHECK(wifi_problem_from_reason(REASON_NO_AP_FOUND) == WIFI_PROBLEM_NAME_NOT_FOUND);
}

static void found_but_security_does_not_fit(void)
{
    /* The network is in range. Sending the owner to check the name or the distance would be wrong. */
    CHECK(wifi_problem_from_reason(REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY) == WIFI_PROBLEM_SECURITY_MISMATCH);
    CHECK(wifi_problem_from_reason(REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD) == WIFI_PROBLEM_SECURITY_MISMATCH);
}

static void found_but_too_weak(void)
{
    CHECK(wifi_problem_from_reason(REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD) == WIFI_PROBLEM_SIGNAL_TOO_WEAK);
}

static void wrong_password(void)
{
    CHECK(wifi_problem_from_reason(REASON_AUTH_FAIL) == WIFI_PROBLEM_REFUSED);
    CHECK(wifi_problem_from_reason(REASON_4WAY_HANDSHAKE_TIMEOUT) == WIFI_PROBLEM_REFUSED);
    CHECK(wifi_problem_from_reason(REASON_HANDSHAKE_TIMEOUT) == WIFI_PROBLEM_REFUSED);
}

static void signal_lost(void)
{
    CHECK(wifi_problem_from_reason(REASON_BEACON_TIMEOUT) == WIFI_PROBLEM_SIGNAL_LOST);
}

static void anything_else_is_other(void)
{
    CHECK(wifi_problem_from_reason(0) == WIFI_PROBLEM_OTHER);
    CHECK(wifi_problem_from_reason(8) == WIFI_PROBLEM_OTHER);
    CHECK(wifi_problem_from_reason(255) == WIFI_PROBLEM_OTHER);
    CHECK(wifi_problem_from_reason(70000) == WIFI_PROBLEM_OTHER);
}

static void every_problem_has_its_own_text(void)
{
    static const wifi_problem_t ALL[] = {
        WIFI_PROBLEM_NAME_NOT_FOUND, WIFI_PROBLEM_SECURITY_MISMATCH, WIFI_PROBLEM_SIGNAL_TOO_WEAK,
        WIFI_PROBLEM_REFUSED,        WIFI_PROBLEM_SIGNAL_LOST,       WIFI_PROBLEM_OTHER,
    };
    const size_t count = sizeof(ALL) / sizeof(ALL[0]);
    for (size_t i = 0; i < count; i++) {
        const char *text = wifi_problem_text(ALL[i]);
        CHECK(text != NULL && strlen(text) > 0);
        for (size_t j = 0; j < i; j++) {
            CHECK(strcmp(text, wifi_problem_text(ALL[j])) != 0);
        }
    }
    /* A value outside the list still gives usable text. */
    CHECK(strlen(wifi_problem_text((wifi_problem_t)99)) > 0);
}

static void texts_point_at_the_right_thing(void)
{
    CHECK(strstr(wifi_problem_text(WIFI_PROBLEM_NAME_NOT_FOUND), "name") != NULL);
    CHECK(strstr(wifi_problem_text(WIFI_PROBLEM_NAME_NOT_FOUND), "2.4 GHz") != NULL);
    CHECK(strstr(wifi_problem_text(WIFI_PROBLEM_REFUSED), "password") != NULL);
    CHECK(strstr(wifi_problem_text(WIFI_PROBLEM_SECURITY_MISMATCH), "was found") != NULL);
    CHECK(strstr(wifi_problem_text(WIFI_PROBLEM_SECURITY_MISMATCH), "security") != NULL);
    CHECK(strstr(wifi_problem_text(WIFI_PROBLEM_SIGNAL_TOO_WEAK), "weak") != NULL);
}

int main(void)
{
    name_not_found();
    found_but_security_does_not_fit();
    found_but_too_weak();
    wrong_password();
    signal_lost();
    anything_else_is_other();
    every_problem_has_its_own_text();
    texts_point_at_the_right_thing();
    CHECK_DONE();
}
