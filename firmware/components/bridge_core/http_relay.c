#include "http_relay.h"

#include <stdio.h>
#include <string.h>

#include "http_framer.h"

void relay_init(relay_t *relay, const relay_io_t *io)
{
    relay->io = io;
    relay->in_len = 0;
    relay->out_len = 0;
}

/* One request on its way through. */
typedef struct {
    relay_t *r;
    const relay_io_t *io;
    relay_result_t result;
    bool client_gone;
    bool reply_started; /* part of the printer's reply has reached the client */
} job_t;

/* Drops the first `n` bytes of a buffer. */
static void consume(uint8_t *buf, size_t *len, size_t n)
{
    *len -= n;
    memmove(buf, buf + n, *len);
}

static void to_client(job_t *j, const void *data, size_t len)
{
    if (!j->client_gone && len > 0 && !j->io->client_write(j->io->ctx, data, len)) {
        j->client_gone = true;
    }
}

/* The bridge's own answer, for when the printer has none to give. */
static void answer(job_t *j, const char *status, const char *text)
{
    char reply[320];
    int n = snprintf(reply, sizeof(reply),
                     "HTTP/1.1 %s\r\nContent-Type: text/plain\r\nContent-Length: %u\r\n"
                     "Connection: close\r\n\r\n%s",
                     status, (unsigned)strlen(text), text);
    to_client(j, reply, (size_t)n);
}

static bool client_here(job_t *j)
{
    if (!j->client_gone && !j->io->client_alive(j->io->ctx)) {
        j->client_gone = true;
    }
    return !j->client_gone;
}

/* ---- Request ---- */

static void refuse_long_head(job_t *j)
{
    j->result.outcome = RELAY_BAD_REQUEST;
    answer(j, "431 Request Header Fields Too Large",
           "The request headers are too long for the printer bridge.\n");
}

/* Reads until a whole request head is buffered. False: `outcome` says why not. */
static bool read_request_head(job_t *j, http_head_t *head)
{
    relay_t *r = j->r;
    uint32_t waited = 0;
    for (;;) {
        http_head_result_t parsed = http_parse_request((const char *)r->in, r->in_len, head);
        if (parsed == HTTP_HEAD_OK) {
            return true;
        }
        if (parsed == HTTP_HEAD_BAD) {
            j->result.outcome = RELAY_BAD_REQUEST;
            answer(j, "400 Bad Request", "The printer bridge could not read this request.\n");
            return false;
        }
        if (r->in_len == sizeof(r->in)) {
            refuse_long_head(j);
            return false;
        }
        int n = j->io->client_read(j->io->ctx, r->in + r->in_len, sizeof(r->in) - r->in_len,
                                   RELAY_SLICE_MS);
        if (n > 0) {
            r->in_len += (size_t)n;
            continue;
        }
        waited += RELAY_SLICE_MS;
        if (n == RELAY_IO_GONE || waited >= (r->in_len > 0 ? RELAY_HEAD_MS : RELAY_IDLE_MS)) {
            j->result.outcome = RELAY_NO_REQUEST;
            return false;
        }
    }
}

/*
 * Reads until the buffer is full or holds the whole body. A job's settings are
 * at its start, and being cut off inside them is what the printer cannot take.
 * They fit in the buffer with room to spare.
 */
static bool read_first_part(job_t *j, const http_body_t *body)
{
    relay_t *r = j->r;
    uint32_t silent = 0;
    for (;;) {
        http_body_t ahead = *body;
        http_body_feed(&ahead, r->in, r->in_len);
        if (ahead.bad) {
            j->result.outcome = RELAY_BAD_REQUEST;
            answer(j, "400 Bad Request", "The printer bridge could not read this request.\n");
            return false;
        }
        if (ahead.done || r->in_len == sizeof(r->in)) {
            return true;
        }
        int n = j->io->client_read(j->io->ctx, r->in + r->in_len, sizeof(r->in) - r->in_len,
                                   RELAY_SLICE_MS);
        if (n > 0) {
            r->in_len += (size_t)n;
            silent = 0;
            continue;
        }
        silent += RELAY_SLICE_MS;
        if (n == RELAY_IO_GONE || silent >= RELAY_BODY_MS) {
            j->result.outcome = RELAY_CLIENT_LEFT;
            return false;
        }
    }
}

/* Waits for a free channel with nothing left over on it. */
static bool claim_printer(job_t *j)
{
    bool was_reset = false;
    for (;;) {
        relay_io_result_t claimed = j->io->printer_claim(j->io->ctx, RELAY_SLICE_MS);
        if (claimed == RELAY_IO_GONE) {
            j->result.outcome = RELAY_NO_PRINTER;
            answer(j, "503 Service Unavailable", "The printer is not connected to the bridge.\n");
            return false;
        }
        if (claimed == RELAY_IO_OK) {
            if (!j->io->printer_has_data(j->io->ctx)) {
                return true;
            }
            /* Left over from an earlier request. It must not become the reply to this one. */
            j->io->printer_release(j->io->ctx, false);
            if (was_reset) {
                j->result.outcome = RELAY_PRINTER_FAILED;
                answer(j, "502 Bad Gateway", "The printer sent data nobody asked for.\n");
                return false;
            }
            was_reset = true;
        }
        if (!client_here(j)) {
            j->result.outcome = RELAY_CLIENT_LEFT;
            return false;
        }
    }
}

typedef enum {
    SENT,
    STOPPED_CLIENT,  /* the client left or went silent: the job is incomplete */
    STOPPED_BAD,     /* the client's data makes no sense */
    STOPPED_PRINTER, /* the printer is gone */
    STOPPED_EARLY,   /* the printer replied and takes no more data */
} send_result_t;

static send_result_t send_piece(job_t *j, const uint8_t *data, size_t len)
{
    uint32_t after_reply = 0;
    if (j->io->printer_send(j->io->ctx, data, len) != RELAY_IO_OK) {
        return STOPPED_PRINTER;
    }
    for (;;) {
        relay_io_result_t sent = j->io->printer_sent(j->io->ctx, RELAY_SLICE_MS);
        if (sent == RELAY_IO_OK) {
            return SENT;
        }
        if (sent == RELAY_IO_GONE) {
            return STOPPED_PRINTER;
        }
        /* Out of paper or busy can last for hours. It is the client's choice to keep waiting. */
        if (!client_here(j)) {
            return STOPPED_CLIENT;
        }
        if (j->io->printer_has_data(j->io->ctx)) {
            after_reply += RELAY_SLICE_MS;
            if (after_reply >= RELAY_EARLY_REPLY_MS) {
                return STOPPED_EARLY;
            }
        }
    }
}

static send_result_t send_body(job_t *j, http_body_t *body)
{
    relay_t *r = j->r;
    uint32_t silent = 0;
    while (!body->done) {
        if (r->in_len == 0) {
            int n = j->io->client_read(j->io->ctx, r->in, sizeof(r->in), RELAY_SLICE_MS);
            if (n == RELAY_IO_GONE) {
                j->client_gone = true;
                return STOPPED_CLIENT;
            }
            if (n <= 0) {
                silent += RELAY_SLICE_MS;
                if (silent >= RELAY_EARLY_REPLY_MS && j->io->printer_has_data(j->io->ctx)) {
                    return STOPPED_EARLY;
                }
                if (silent >= RELAY_BODY_MS) {
                    return STOPPED_CLIENT;
                }
                continue;
            }
            silent = 0;
            r->in_len = (size_t)n;
        }
        http_body_t before = *body;
        size_t used = http_body_feed(body, r->in, r->in_len);
        if (body->bad) {
            *body = before; /* the printer got nothing of this piece */
            return STOPPED_BAD;
        }
        send_result_t sent = send_piece(j, r->in, used);
        if (sent != SENT) {
            return sent;
        }
        j->result.body_bytes += used;
        consume(r->in, &r->in_len, used);
    }
    return SENT;
}

/*
 * Brings a cut-off request to its stated end, so that the printer is ready for
 * the next one. `patience_ms`: how long the printer may take no data; 0 = for as
 * long as it is there, because it may be out of paper.
 */
static bool finish_request(job_t *j, http_body_t *body, uint32_t patience_ms)
{
    relay_t *r = j->r;
    size_t filled = 0;
    for (;;) {
        /* First whatever was still on its way. */
        uint32_t waited = 0;
        relay_io_result_t sent;
        while ((sent = j->io->printer_sent(j->io->ctx, RELAY_SLICE_MS)) == RELAY_IO_TIMEOUT) {
            waited += RELAY_SLICE_MS;
            if (patience_ms > 0 && waited >= patience_ms) {
                return false;
            }
        }
        if (sent != RELAY_IO_OK || filled > RELAY_FINISH_BYTES) {
            return false;
        }
        size_t n = http_body_finish(body, r->in, sizeof(r->in));
        if (n == 0) {
            return body->done;
        }
        filled += n;
        if (j->io->printer_send(j->io->ctx, r->in, n) != RELAY_IO_OK) {
            return false;
        }
    }
}

/* ---- Reply ---- */

/* Adds to the reply buffer. False: the printer is gone, or the wait is not worth it any more. */
static bool read_more_reply(job_t *j)
{
    relay_t *r = j->r;
    uint32_t alone = 0;
    for (;;) {
        int n = j->io->printer_read(j->io->ctx, r->out + r->out_len, sizeof(r->out) - r->out_len,
                                    RELAY_SLICE_MS);
        if (n > 0) {
            r->out_len += (size_t)n;
            return true;
        }
        if (n == RELAY_IO_GONE) {
            return false;
        }
        /* While the client waits, so does the bridge. */
        if (!client_here(j)) {
            alone += RELAY_SLICE_MS;
            if (alone >= RELAY_ABANDONED_MS) {
                return false;
            }
        }
    }
}

static bool read_reply_head(job_t *j, bool to_head, http_head_t *head)
{
    relay_t *r = j->r;
    for (;;) {
        http_head_result_t parsed =
            http_parse_reply((const char *)r->out, r->out_len, to_head, head);
        if (parsed == HTTP_HEAD_OK) {
            if (head->status >= 200) {
                return true;
            }
            /* "Continue" and the like. The client already got its own from the bridge. */
            consume(r->out, &r->out_len, head->head_len);
        } else if (parsed == HTTP_HEAD_BAD || r->out_len == sizeof(r->out) || !read_more_reply(j)) {
            return false;
        }
    }
}

/* A reply without a stated length ends when the printer falls silent. */
static bool read_until_silent(job_t *j)
{
    relay_t *r = j->r;
    uint32_t silent = 0;
    while (silent < RELAY_UNTIL_CLOSE_MS) {
        int n = j->io->printer_read(j->io->ctx, r->out, sizeof(r->out), RELAY_SLICE_MS);
        if (n > 0) {
            r->out_len = (size_t)n;
            return true;
        }
        if (n == RELAY_IO_GONE) {
            return false;
        }
        silent += RELAY_SLICE_MS;
    }
    return false;
}

/* Returns true if the reply reached its end. */
static bool pass_reply_body(job_t *j, const http_head_t *head)
{
    relay_t *r = j->r;
    uint64_t unwanted = 0;
    http_body_t body;
    http_body_start(&body, head);
    while (!body.done) {
        if (r->out_len == 0) {
            if (body.kind == HTTP_BODY_UNTIL_CLOSE) {
                if (!read_until_silent(j)) {
                    return true;
                }
            } else if (!read_more_reply(j)) {
                return false;
            }
        }
        size_t used = http_body_feed(&body, r->out, r->out_len);
        if (body.bad) {
            return false;
        }
        to_client(j, r->out, used);
        consume(r->out, &r->out_len, used);
        if (j->client_gone) {
            unwanted += used;
            if (unwanted > RELAY_ABANDONED_BYTES) {
                return false;
            }
        }
    }
    return true;
}

/* Returns true if the reply ended where it should and nothing follows it. */
static bool pass_reply(job_t *j, const http_head_t *request)
{
    relay_t *r = j->r;
    http_head_t head;
    r->out_len = 0;
    if (!read_reply_head(j, request->is_head, &head)) {
        j->result.outcome = RELAY_PRINTER_FAILED;
        return false;
    }
    j->result.status = head.status;
    to_client(j, r->out, head.head_len);
    j->reply_started = true;
    consume(r->out, &r->out_len, head.head_len);

    if (!pass_reply_body(j, &head)) {
        j->result.outcome = RELAY_PRINTER_FAILED;
        return false;
    }
    j->result.outcome = RELAY_DONE;
    j->result.keep_open = !request->close && !head.close && head.body != HTTP_BODY_UNTIL_CLOSE;
    return head.body != HTTP_BODY_UNTIL_CLOSE && r->out_len == 0;
}

/* ---- Both ---- */

/* Returns true if the printer's channel is fit for the next request. */
static bool pass_both(job_t *j, const http_head_t *request, http_body_t *body, size_t head_len)
{
    bool clean;
    send_result_t sent = send_piece(j, j->r->out, head_len);
    if (sent == SENT) {
        sent = send_body(j, body);
    }
    switch (sent) {
    case SENT:
        return pass_reply(j, request);
    case STOPPED_EARLY:
        clean = pass_reply(j, request);
        j->result.keep_open = false; /* the rest of the request is still on its way */
        return finish_request(j, body, RELAY_EARLY_REPLY_MS) && clean;
    case STOPPED_BAD:
    case STOPPED_CLIENT:
        if (sent == STOPPED_BAD) {
            answer(j, "400 Bad Request", "The printer bridge could not read this request.\n");
        }
        /* The printer's reply is about a job the client did not send. Nobody gets it. */
        j->client_gone = true;
        clean = finish_request(j, body, 0) && pass_reply(j, request);
        j->result.outcome = sent == STOPPED_BAD ? RELAY_BAD_REQUEST : RELAY_CLIENT_LEFT;
        j->result.keep_open = false;
        return clean;
    case STOPPED_PRINTER:
    default:
        j->result.outcome = RELAY_PRINTER_FAILED;
        return false;
    }
}

relay_result_t relay_one(relay_t *relay)
{
    job_t j = {.r = relay, .io = relay->io};
    http_head_t request;
    if (!read_request_head(&j, &request)) {
        return j.result;
    }
    http_body_t body;
    http_body_start(&body, &request);
    /* The reply buffer is free until the reply starts, so the cleaned head waits there. */
    size_t head_len = http_clean_request((const char *)relay->in, &request, (char *)relay->out,
                                         sizeof(relay->out));
    if (head_len == 0) {
        refuse_long_head(&j);
        return j.result;
    }
    consume(relay->in, &relay->in_len, request.head_len);
    if (request.expect_continue && !body.done) {
        static const char GO_ON[] = "HTTP/1.1 100 Continue\r\n\r\n";
        to_client(&j, GO_ON, sizeof(GO_ON) - 1);
    }
    if (!read_first_part(&j, &body) || !claim_printer(&j)) {
        return j.result;
    }

    bool clean = pass_both(&j, &request, &body, head_len);
    relay->io->printer_release(relay->io->ctx, clean);

    if (j.client_gone) {
        if (j.result.outcome != RELAY_BAD_REQUEST) {
            j.result.outcome = RELAY_CLIENT_LEFT;
        }
        j.result.keep_open = false;
    } else if (j.result.outcome == RELAY_PRINTER_FAILED && !j.reply_started) {
        answer(&j, "502 Bad Gateway", "The printer stopped answering.\n");
    }
    return j.result;
}
