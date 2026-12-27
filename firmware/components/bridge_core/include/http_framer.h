/*
 * Finds where one HTTP/1.1 message ends and the next begins.
 *
 * The USB link to the printer is one endless byte stream: nothing closes at
 * the end of a reply. The bridge has to know each message's end to pair every
 * reply with its request.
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

typedef enum {
    HTTP_BODY_NONE,
    HTTP_BODY_LENGTH,      /* Content-Length */
    HTTP_BODY_CHUNKED,     /* Transfer-Encoding: chunked */
    HTTP_BODY_UNTIL_CLOSE, /* a reply that states no length */
} http_body_kind_t;

typedef struct {
    size_t head_len; /* bytes up to and including the blank line */
    int status;      /* replies only */
    bool is_head;    /* requests only: the method is HEAD */
    bool close;      /* the connection ends after this message */
    bool expect_continue;
    http_body_kind_t body;
    uint64_t content_length; /* only for HTTP_BODY_LENGTH */
} http_head_t;

typedef enum { HTTP_HEAD_OK, HTTP_HEAD_INCOMPLETE, HTTP_HEAD_BAD } http_head_result_t;

http_head_result_t http_parse_request(const char *data, size_t len, http_head_t *out);

/* `to_head`: this answers a HEAD request, so it has no body whatever it says. */
http_head_result_t http_parse_reply(const char *data, size_t len, bool to_head, http_head_t *out);

/*
 * Copies a complete request head without the headers that only concern the
 * network connection (Connection, Keep-Alive, Proxy-Connection, Upgrade) and
 * without Expect, which the bridge answers itself.
 * Scan settings sent as text/xml are relabelled application/xml. The DCP-T220
 * ignores them otherwise and scans at 200 dpi, without the bottom of an A4 page.
 * Returns the new length, or 0 if it does not fit in `size` bytes.
 */
size_t http_clean_request(const char *data, const http_head_t *head, char *out, size_t size);

typedef struct {
    http_body_kind_t kind;
    uint64_t left; /* bytes left in the body, or in the current chunk */
    uint8_t state;
    bool any_digit;
    bool line_empty;
    bool done;
    bool bad; /* not valid chunked data: the message's end is unknown */
} http_body_t;

void http_body_start(http_body_t *body, const http_head_t *head);

/* Returns how many of the `len` bytes belong to this body. The rest is the next message. */
size_t http_body_feed(http_body_t *body, const uint8_t *data, size_t len);

/*
 * For a body that was cut off: writes the next bytes (up to `size`) that bring
 * it to a valid end, and counts them as fed. Returns 0 once it is done.
 * Missing data becomes 0xff, which is white in the raster format printers take.
 */
size_t http_body_finish(http_body_t *body, uint8_t *buf, size_t size);

#ifdef __cplusplus
}
#endif
