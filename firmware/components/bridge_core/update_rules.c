#include "update_rules.h"

#include <stdio.h>
#include <string.h>

void update_to_hex(const uint8_t *data, size_t len, char *out)
{
    static const char DIGITS[] = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        out[2 * i] = DIGITS[data[i] >> 4];
        out[2 * i + 1] = DIGITS[data[i] & 15];
    }
    out[2 * len] = '\0';
}

static int digit_value(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

size_t update_from_hex(const char *hex, uint8_t *out, size_t size)
{
    size_t len = strlen(hex);
    if (len % 2 != 0 || len / 2 > size) {
        return 0;
    }
    for (size_t i = 0; i < len / 2; i++) {
        int high = digit_value(hex[2 * i]);
        int low = digit_value(hex[2 * i + 1]);
        if (high < 0 || low < 0) {
            return 0;
        }
        out[i] = (uint8_t)(high * 16 + low);
    }
    return len / 2;
}

void update_ticket_issue(update_ticket_t *ticket, const uint8_t random[UPDATE_NONCE_BYTES],
                         uint32_t now_ms)
{
    update_to_hex(random, UPDATE_NONCE_BYTES, ticket->nonce);
    ticket->issued_ms = now_ms;
    ticket->live = true;
}

size_t update_ticket_use(update_ticket_t *ticket, const char *sha256_hex, uint32_t now_ms,
                         char *out, size_t size)
{
    bool live = ticket->live && now_ms - ticket->issued_ms < UPDATE_TICKET_MS;
    ticket->live = false;
    uint8_t sha256[UPDATE_SHA256_HEX / 2];
    if (!live || update_from_hex(sha256_hex, sha256, sizeof(sha256)) != sizeof(sha256)) {
        return 0;
    }
    int n = snprintf(out, size, "printer-bridge-update\n%s\n%s\n", ticket->nonce, sha256_hex);
    return n > 0 && (size_t)n < size ? (size_t)n : 0;
}

update_verdict_t update_trial_check(update_trial_t *trial, bool reachable, uint32_t now_ms)
{
    if (reachable && !trial->reachable) {
        trial->reachable_ms = now_ms;
    }
    trial->reachable = reachable;
    if (reachable) {
        return now_ms - trial->reachable_ms >= UPDATE_STEADY_MS ? UPDATE_TRIAL_KEEP
                                                                : UPDATE_TRIAL_WAIT;
    }
    return now_ms - trial->started_ms >= UPDATE_TRIAL_MS ? UPDATE_TRIAL_GO_BACK : UPDATE_TRIAL_WAIT;
}
