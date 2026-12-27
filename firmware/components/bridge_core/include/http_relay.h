/*
 * Passes HTTP requests from one network client to the printer, and the
 * printer's replies back, one at a time.
 *
 * All input and output goes through relay_io_t, so this is plain C with no
 * ESP-IDF includes and is tested on a PC (see firmware/test_host).
 *
 * Two rules shape it:
 * - A reply must never reach the wrong request. A USB channel is handed back
 *   as "clean" only when both messages ended exactly where they should.
 * - The printer must never be left with half a request. The DCP-T220 then stops
 *   answering, and resetting the USB channel does not help (tried on a Mac). So
 *   nothing is sent until the first part of the body is here, and a job that is
 *   cut off later is filled up to its stated end. Its client is never told that
 *   it went well: it gets an error or a closed connection.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RELAY_BUFFER_SIZE 4096 /* also the longest request or reply head */

#define RELAY_SLICE_MS 500             /* how often a wait checks that the client is still there */
#define RELAY_IDLE_MS 15000            /* a connection with no request */
#define RELAY_HEAD_MS 10000            /* a request head that stopped arriving */
#define RELAY_BODY_MS 300000           /* a job that stopped arriving; slow pages take time to prepare */
#define RELAY_EARLY_REPLY_MS 5000      /* the printer replied already and no longer takes data */
#define RELAY_FINISH_BYTES (64 * 1024 * 1024) /* longest filling up of a cut-off job */
#define RELAY_ABANDONED_MS 300000       /* the client left; wait this long for the reply */
#define RELAY_ABANDONED_BYTES (256 * 1024) /* ... and read at most this much of it */
#define RELAY_UNTIL_CLOSE_MS 5000      /* silence that ends a reply with no stated length */

typedef enum {
    RELAY_IO_OK = 0,
    RELAY_IO_TIMEOUT = -1, /* nothing happened yet; try again */
    RELAY_IO_GONE = -2,    /* closed, unplugged or failed */
} relay_io_result_t;

typedef struct {
    void *ctx;

    /* Return the number of bytes read (1 or more), RELAY_IO_TIMEOUT or RELAY_IO_GONE. */
    int (*client_read)(void *ctx, uint8_t *buf, size_t size, uint32_t timeout_ms);
    int (*printer_read)(void *ctx, uint8_t *buf, size_t size, uint32_t timeout_ms);

    bool (*client_write)(void *ctx, const uint8_t *data, size_t len); /* all of it, or false */
    bool (*client_alive)(void *ctx);

    /* A free channel to the printer. TIMEOUT: all are busy. GONE: there is no printer. */
    relay_io_result_t (*printer_claim)(void *ctx, uint32_t timeout_ms);
    /* `clean` false: the channel must be reset before its next use. */
    void (*printer_release)(void *ctx, bool clean);

    /* Starts sending up to RELAY_BUFFER_SIZE bytes. The data is copied. */
    relay_io_result_t (*printer_send)(void *ctx, const uint8_t *data, size_t len);
    /* Waits for that to finish. A printer that is out of paper gives TIMEOUT for as long as it lasts. */
    relay_io_result_t (*printer_sent)(void *ctx, uint32_t timeout_ms);
    bool (*printer_has_data)(void *ctx);
} relay_io_t;

typedef enum {
    RELAY_DONE,           /* request and reply passed on completely */
    RELAY_NO_REQUEST,     /* the client closed or stayed idle */
    RELAY_BAD_REQUEST,    /* not a request the bridge can follow */
    RELAY_NO_PRINTER,     /* no printer to send it to */
    RELAY_CLIENT_LEFT,    /* the client went away part-way */
    RELAY_PRINTER_FAILED, /* the printer went away or gave a reply that makes no sense */
} relay_outcome_t;

typedef struct {
    relay_outcome_t outcome;
    bool keep_open;      /* the client's connection can carry another request */
    int status;          /* the printer's HTTP status, 0 if it gave none */
    uint64_t body_bytes; /* request body bytes the printer accepted */
} relay_result_t;

/* Big: allocate it, do not put it on a task's stack. */
typedef struct {
    const relay_io_t *io;
    size_t in_len;
    size_t out_len;
    uint8_t in[RELAY_BUFFER_SIZE];  /* from the client */
    uint8_t out[RELAY_BUFFER_SIZE]; /* from the printer */
} relay_t;

void relay_init(relay_t *relay, const relay_io_t *io);

/* Handles one request. Call it again on the same client while keep_open is true. */
relay_result_t relay_one(relay_t *relay);

#ifdef __cplusplus
}
#endif
