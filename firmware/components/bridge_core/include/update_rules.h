/*
 * The rules for updating the firmware over Wi-Fi: who may do it, and whether
 * the new firmware is kept.
 *
 * Every update is signed on the owner's computer. The bridge only knows the
 * public key, so nothing secret can be read from the firmware or the network.
 * The signature covers a number the bridge hands out once, so an old update
 * cannot be recorded and sent again.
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

#define UPDATE_NONCE_BYTES 16
#define UPDATE_SHA256_HEX 64
#define UPDATE_TICKET_MS (5 * 60 * 1000)  /* how long a handed-out number can be used */
#define UPDATE_TRIAL_MS (3 * 60 * 1000)   /* new firmware must be reachable by then */
#define UPDATE_STEADY_MS (15 * 1000)      /* ... and stay so for this long */

/* `out` needs 2 * len + 1 bytes. */
void update_to_hex(const uint8_t *data, size_t len, char *out);

/* Returns the number of bytes, or 0 if the text is not hex or does not fit. */
size_t update_from_hex(const char *hex, uint8_t *out, size_t size);

typedef struct {
    char nonce[2 * UPDATE_NONCE_BYTES + 1];
    uint32_t issued_ms;
    bool live;
} update_ticket_t;

/* Hands out a new number. The one before it stops working. */
void update_ticket_issue(update_ticket_t *ticket, const uint8_t random[UPDATE_NONCE_BYTES],
                         uint32_t now_ms);

/*
 * Uses the ticket up and writes the text that must have been signed for a file
 * with this SHA-256. Returns its length, or 0 if there is nothing valid to check.
 */
size_t update_ticket_use(update_ticket_t *ticket, const char *sha256_hex, uint32_t now_ms,
                         char *out, size_t size);

typedef enum { UPDATE_TRIAL_WAIT, UPDATE_TRIAL_KEEP, UPDATE_TRIAL_GO_BACK } update_verdict_t;

typedef struct {
    uint32_t started_ms;
    uint32_t reachable_ms; /* since when, if `reachable` */
    bool reachable;
} update_trial_t;

/* Call regularly. `reachable`: the bridge is on Wi-Fi and would accept another update. */
update_verdict_t update_trial_check(update_trial_t *trial, bool reachable, uint32_t now_ms);

#ifdef __cplusplus
}
#endif
