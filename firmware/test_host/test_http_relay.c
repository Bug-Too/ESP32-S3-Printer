#include <stdlib.h>

#include "check.h"
#include "http_relay.h"

/* A client that sends a fixed text, and a printer that answers with a fixed text. */
typedef struct {
    const char *to_send;
    size_t sent;
    size_t read_step;       /* bytes per read, 0 = as many as fit */
    bool hangs_up;          /* closes after its text; otherwise it stays, silent */
    uint32_t leaves_after;  /* gone once this much time has passed, 0 = never */
    size_t write_limit;     /* stops accepting after this many bytes, 0 = never */
    char got[20000];
    size_t got_len;

    bool no_printer;
    int busy_claims;        /* claims that find every channel busy first */
    const char *reply;
    size_t reply_len;       /* 0 = strlen(reply) */
    size_t reply_after;     /* the reply is ready once the printer took this many bytes */
    uint32_t reply_at;      /* ... and not before this time */
    size_t reply_read;
    size_t jams_after;      /* takes no more data after this many bytes, 0 = never */
    uint32_t jam_clears_at; /* time at which it takes data again, 0 = never */
    size_t unplugged_after; /* 0 = never */
    uint32_t unplugged_at;  /* a time, 0 = never */
    const char *reply_once_reset; /* takes the place of `reply` when the channel is reset */
    size_t reply_cut;       /* unplugged after this many reply bytes, 0 = never */
    char took[20000];
    size_t took_len;
    bool pending;
    int claims, clean, dirty;

    uint32_t now;
} world_t;

static world_t w;
static relay_t *relay;

static bool client_here(void) { return w.leaves_after == 0 || w.now < w.leaves_after; }

static int client_read(void *ctx, uint8_t *buf, size_t size, uint32_t timeout_ms)
{
    (void)ctx;
    if (!client_here()) return RELAY_IO_GONE;
    size_t n = strlen(w.to_send) - w.sent;
    if (n == 0) {
        if (w.hangs_up) return RELAY_IO_GONE;
        w.now += timeout_ms;
        return RELAY_IO_TIMEOUT;
    }
    if (w.read_step > 0 && n > w.read_step) n = w.read_step;
    if (n > size) n = size;
    CHECK(size > 0);
    memcpy(buf, w.to_send + w.sent, n);
    w.sent += n;
    return (int)n;
}

static bool client_alive(void *ctx)
{
    (void)ctx;
    return client_here() && !(w.hangs_up && w.sent == strlen(w.to_send));
}

static bool client_write(void *ctx, const uint8_t *data, size_t len)
{
    if (!client_alive(ctx) || (w.write_limit > 0 && w.got_len + len > w.write_limit)) return false;
    CHECK(w.got_len + len < sizeof(w.got));
    memcpy(w.got + w.got_len, data, len);
    w.got_len += len;
    return true;
}

static relay_io_result_t printer_claim(void *ctx, uint32_t timeout_ms)
{
    (void)ctx;
    if (w.no_printer) return RELAY_IO_GONE;
    if (w.busy_claims > 0) {
        w.busy_claims--;
        w.now += timeout_ms;
        return RELAY_IO_TIMEOUT;
    }
    w.claims++;
    return RELAY_IO_OK;
}

static void printer_release(void *ctx, bool clean)
{
    (void)ctx;
    if (clean) {
        w.clean++;
        return;
    }
    w.dirty++;
    if (w.reply_once_reset != NULL) {
        w.reply = w.reply_once_reset;
        w.reply_read = 0;
        w.reply_after = 1;
    }
}

static bool unplugged(void)
{
    return (w.unplugged_at > 0 && w.now >= w.unplugged_at) ||
           (w.unplugged_after > 0 && w.took_len >= w.unplugged_after) ||
           (w.reply_cut > 0 && w.reply_read >= w.reply_cut);
}

static relay_io_result_t printer_send(void *ctx, const uint8_t *data, size_t len)
{
    (void)ctx;
    CHECK(!w.pending);
    CHECK(len > 0 && len <= RELAY_BUFFER_SIZE);
    if (unplugged()) return RELAY_IO_GONE;
    CHECK(w.took_len + len < sizeof(w.took));
    memcpy(w.took + w.took_len, data, len);
    w.took_len += len;
    w.pending = true;
    return RELAY_IO_OK;
}

static relay_io_result_t printer_sent(void *ctx, uint32_t timeout_ms)
{
    (void)ctx;
    if (unplugged()) return RELAY_IO_GONE;
    if (w.jams_after > 0 && w.took_len > w.jams_after && (w.jam_clears_at == 0 || w.now < w.jam_clears_at)) {
        w.now += timeout_ms;
        return RELAY_IO_TIMEOUT;
    }
    w.pending = false;
    return RELAY_IO_OK;
}

static size_t reply_size(void) { return w.reply_len > 0 ? w.reply_len : strlen(w.reply); }

static bool printer_has_data(void *ctx)
{
    (void)ctx;
    return w.took_len >= w.reply_after && w.now >= w.reply_at && w.reply_read < reply_size() && !unplugged();
}

static int printer_read(void *ctx, uint8_t *buf, size_t size, uint32_t timeout_ms)
{
    if (unplugged()) return RELAY_IO_GONE;
    if (!printer_has_data(ctx)) {
        w.now += timeout_ms;
        return RELAY_IO_TIMEOUT;
    }
    size_t n = reply_size() - w.reply_read;
    if (n > size) n = size;
    if (n > 64) n = 64; /* the size of a USB packet */
    CHECK(size > 0);
    memcpy(buf, w.reply + w.reply_read, n);
    w.reply_read += n;
    return (int)n;
}

static const relay_io_t IO = {
    NULL, client_read, printer_read, client_write, client_alive, printer_claim, printer_release,
    printer_send, printer_sent, printer_has_data,
};

#define JOB_HEAD "POST /ipp/print HTTP/1.1\r\nHost: b\r\nContent-Length: 10\r\n\r\n"
#define JOB JOB_HEAD "0123456789"
#define OK_REPLY "HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\ndone"

/* A new world where the printer answers `to_send` once it has all of it. */
static void begin(const char *to_send, const char *reply)
{
    memset(&w, 0, sizeof(w));
    w.to_send = to_send;
    w.reply = reply;
    w.reply_after = strlen(to_send);
    relay_init(relay, &IO);
}

static const char *got(void) { w.got[w.got_len] = '\0'; return w.got; }
static const char *took(void) { w.took[w.took_len] = '\0'; return w.took; }
static bool got_starts(const char *s) { return strncmp(got(), s, strlen(s)) == 0; }

static void test_passes_a_job_and_its_reply(void)
{
    for (size_t step = 0; step < 12; step++) {
        begin(JOB, OK_REPLY);
        w.read_step = step;
        relay_result_t r = relay_one(relay);
        CHECK(r.outcome == RELAY_DONE && r.keep_open && r.status == 200 && r.body_bytes == 10);
        CHECK_STR(took(), JOB);
        CHECK_STR(got(), OK_REPLY);
        CHECK(w.claims == 1 && w.clean == 1 && w.dirty == 0);
    }
}

static void test_passes_chunked_both_ways(void)
{
    const char *job = "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n\r\n";
    const char *reply = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n0\r\n\r\n";
    begin(job, reply);
    relay_result_t r = relay_one(relay);
    CHECK(r.outcome == RELAY_DONE && r.keep_open);
    CHECK_STR(took(), job);
    CHECK_STR(got(), reply);
    CHECK(w.clean == 1);
}

static void test_second_request_already_in_the_buffer(void)
{
    begin("GET /1 HTTP/1.1\r\n\r\nGET /2 HTTP/1.1\r\n\r\n", OK_REPLY);
    w.reply_after = 1;
    CHECK(relay_one(relay).outcome == RELAY_DONE);
    CHECK_STR(took(), "GET /1 HTTP/1.1\r\n\r\n");
    w.reply_read = 0;
    w.reply_after = w.took_len + 1;
    CHECK(relay_one(relay).outcome == RELAY_DONE);
    CHECK_STR(took(), "GET /1 HTTP/1.1\r\n\r\nGET /2 HTTP/1.1\r\n\r\n");
    CHECK(relay_one(relay).outcome == RELAY_NO_REQUEST);
    CHECK(w.claims == 2 && w.clean == 2);
}

static void test_big_job(void)
{
    static char job[12000];
    int head = snprintf(job, sizeof(job), "POST / HTTP/1.1\r\nContent-Length: 11000\r\n\r\n");
    memset(job + head, 'x', 11000);
    job[head + 11000] = '\0';
    begin(job, OK_REPLY);
    relay_result_t r = relay_one(relay);
    CHECK(r.outcome == RELAY_DONE && r.body_bytes == 11000);
    CHECK_STR(took(), job);
}

static void test_answers_expect_itself(void)
{
    begin("POST / HTTP/1.1\r\nExpect: 100-continue\r\nContent-Length: 2\r\n\r\nhi", OK_REPLY);
    w.reply_after = 1;
    CHECK(relay_one(relay).outcome == RELAY_DONE);
    CHECK_STR(took(), "POST / HTTP/1.1\r\nContent-Length: 2\r\n\r\nhi");
    CHECK_STR(got(), "HTTP/1.1 100 Continue\r\n\r\n" OK_REPLY);
}

static void test_drops_interim_replies(void)
{
    begin(JOB, "HTTP/1.1 100 Continue\r\n\r\n" OK_REPLY);
    CHECK(relay_one(relay).outcome == RELAY_DONE);
    CHECK_STR(got(), OK_REPLY);
    CHECK(w.clean == 1);
}

static void test_close_is_honoured(void)
{
    begin("GET / HTTP/1.1\r\nConnection: close\r\n\r\n", OK_REPLY);
    w.reply_after = 1;
    relay_result_t r = relay_one(relay);
    CHECK(r.outcome == RELAY_DONE && !r.keep_open);
    CHECK_STR(took(), "GET / HTTP/1.1\r\n\r\n");
    CHECK(w.clean == 1);

    begin(JOB, "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
    r = relay_one(relay);
    CHECK(r.outcome == RELAY_DONE && !r.keep_open);
}

static void test_no_printer(void)
{
    begin(JOB, OK_REPLY);
    w.no_printer = true;
    relay_result_t r = relay_one(relay);
    CHECK(r.outcome == RELAY_NO_PRINTER && !r.keep_open);
    CHECK(got_starts("HTTP/1.1 503 "));
    CHECK(strstr(got(), "\r\nConnection: close\r\n") != NULL);
    CHECK(w.clean + w.dirty == 0);
}

static void test_waits_for_a_busy_printer(void)
{
    begin(JOB, OK_REPLY);
    w.busy_claims = 1000;
    CHECK(relay_one(relay).outcome == RELAY_DONE);

    begin(JOB, OK_REPLY);
    w.busy_claims = 1000;
    w.leaves_after = 2000;
    CHECK(relay_one(relay).outcome == RELAY_CLIENT_LEFT);
    CHECK(w.claims == 0 && w.clean + w.dirty == 0);
}

static void test_job_cut_off_by_the_client(void)
{
    begin(JOB_HEAD "012", OK_REPLY);
    w.hangs_up = true;
    relay_result_t r = relay_one(relay);
    CHECK(r.outcome == RELAY_CLIENT_LEFT && !r.keep_open);
    CHECK(w.claims == 0 && w.took_len == 0); /* the printer never hears of it */

    /* Silent for too long counts as cut off. */
    begin(JOB_HEAD "012", OK_REPLY);
    w.reply_after = 1000;
    r = relay_one(relay);
    CHECK(r.outcome == RELAY_CLIENT_LEFT && !r.keep_open);
    CHECK(w.now >= RELAY_BODY_MS && w.now < RELAY_BODY_MS + 2 * RELAY_SLICE_MS);
    CHECK(w.claims == 0);

    /* Broken chunk framing: nobody knows where this job ends. */
    begin("POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n", OK_REPLY);
    w.reply_after = 1000;
    CHECK(relay_one(relay).outcome == RELAY_BAD_REQUEST);
    CHECK(got_starts("HTTP/1.1 400 "));
    CHECK(w.claims == 0);
}

/* The DCP-T220 stops answering if a request it has begun to receive never ends. */
static void test_cut_off_job_is_ended_for_the_printer(void)
{
    static char job[12000];
    int head = snprintf(job, sizeof(job), "POST / HTTP/1.1\r\nContent-Length: 11000\r\n\r\n");
    memset(job + head, 'x', 6000);
    job[head + 6000] = '\0';
    begin(job, OK_REPLY);
    w.hangs_up = true;
    w.reply_after = (size_t)head + 11000;
    relay_result_t r = relay_one(relay);
    CHECK(r.outcome == RELAY_CLIENT_LEFT && !r.keep_open);
    CHECK(w.took_len == (size_t)head + 11000 && memcmp(w.took, job, (size_t)head + 6000) == 0);
    CHECK((uint8_t)w.took[head + 6000] == 0xff && (uint8_t)w.took[w.took_len - 1] == 0xff);
    CHECK(w.reply_read == strlen(OK_REPLY));
    CHECK(w.clean == 1 && w.dirty == 0);

    /* Silent instead of gone: it must not be told that the job went well. */
    begin(job, OK_REPLY);
    w.reply_after = (size_t)head + 11000;
    CHECK(relay_one(relay).outcome == RELAY_CLIENT_LEFT);
    CHECK(w.got_len == 0 && w.clean == 1);

    /* Chunk framing that breaks after the printer got a part. */
    head = snprintf(job, sizeof(job), "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n1770\r\n");
    memset(job + head, 'x', 6000);
    snprintf(job + head + 6000, 20, "\r\nzz\r\n");
    begin(job, OK_REPLY);
    w.reply_after = (size_t)head + 6000;
    r = relay_one(relay);
    CHECK(r.outcome == RELAY_BAD_REQUEST && !r.keep_open);
    CHECK(got_starts("HTTP/1.1 400 ") && strstr(got(), "200 OK") == NULL);
    CHECK(strcmp(took() + w.took_len - 5, "0\r\n\r\n") == 0 && strstr(w.took, "zz") == NULL);
    CHECK(w.clean == 1 && w.dirty == 0);

    /* A stated length no job has: give up instead of feeding the printer for days. */
    CHECK(RELAY_FINISH_BYTES >= 1024 * 1024);
}

static void test_out_of_paper_waits_while_the_client_waits(void)
{
    begin(JOB, OK_REPLY);
    w.jams_after = strlen(JOB_HEAD);
    w.jam_clears_at = w.reply_at = 3600 * 1000;
    CHECK(relay_one(relay).outcome == RELAY_DONE);
    CHECK_STR(got(), OK_REPLY);

    begin(JOB, OK_REPLY);
    w.jams_after = strlen(JOB_HEAD);
    w.jam_clears_at = w.reply_at = 3600 * 1000;
    w.leaves_after = 60000; /* cancelled: the channel is free once there is paper again */
    CHECK(relay_one(relay).outcome == RELAY_CLIENT_LEFT);
    CHECK(w.now >= 3600 * 1000 && w.clean == 1 && w.dirty == 0);

    begin(JOB, OK_REPLY);
    w.jams_after = strlen(JOB_HEAD);
    w.leaves_after = 60000;
    w.unplugged_at = w.reply_at = 90000;
    CHECK(relay_one(relay).outcome == RELAY_CLIENT_LEFT);
    CHECK(w.now < 90000 + 2 * RELAY_SLICE_MS && w.dirty == 1);
}

static void test_printer_unplugged(void)
{
    /* Before any reply: the client is told. */
    begin(JOB, OK_REPLY);
    w.read_step = strlen(JOB_HEAD);
    w.unplugged_after = strlen(JOB_HEAD);
    relay_result_t r = relay_one(relay);
    CHECK(r.outcome == RELAY_PRINTER_FAILED && !r.keep_open);
    CHECK(got_starts("HTTP/1.1 502 "));
    CHECK(w.dirty == 1);

    /* In the middle of the reply: the connection closes, with nothing false added. */
    static char reply[1100];
    int head = snprintf(reply, sizeof(reply), "HTTP/1.1 200 OK\r\nContent-Length: 1000\r\n\r\n");
    memset(reply + head, 'r', 1000);
    begin(JOB, reply);
    w.reply_len = (size_t)head + 1000;
    w.reply_cut = 512;
    r = relay_one(relay);
    CHECK(r.outcome == RELAY_PRINTER_FAILED && !r.keep_open);
    CHECK(w.got_len == 512 && memcmp(w.got, reply, 512) == 0);
    CHECK(w.dirty == 1);
}

static void test_refused_job_still_gets_its_reply(void)
{
    /* The printer answers after the head and then takes no more data. */
    const char *no = "HTTP/1.1 413 Too Large\r\nContent-Length: 0\r\n\r\n";
    begin(JOB, no);
    w.read_step = strlen(JOB_HEAD);
    w.reply_after = strlen(JOB_HEAD);
    w.jams_after = strlen(JOB_HEAD);
    relay_result_t r = relay_one(relay);
    CHECK(r.status == 413 && !r.keep_open);
    CHECK_STR(got(), no);
    CHECK(w.dirty == 1);
    CHECK(w.now <= 2 * (RELAY_EARLY_REPLY_MS + RELAY_SLICE_MS));
}

static void test_client_leaves_before_the_reply(void)
{
    /* Job complete, reply short: read it to its end, so the channel stays clean. */
    begin(JOB, OK_REPLY);
    w.hangs_up = true;
    CHECK(relay_one(relay).outcome == RELAY_CLIENT_LEFT);
    CHECK_STR(took(), JOB);
    CHECK(w.clean == 1 && w.dirty == 0);

    /* The reply never comes: give up after a while and reset. */
    begin(JOB, OK_REPLY);
    w.reply_after = 1000;
    w.hangs_up = true;
    CHECK(relay_one(relay).outcome == RELAY_CLIENT_LEFT);
    CHECK(w.now >= RELAY_ABANDONED_MS && w.now < 2 * RELAY_ABANDONED_MS);
    CHECK(w.dirty == 1);

    /* The reply is huge: do not read all of it for nobody. */
    size_t size = 1024 * 1024;
    char *reply = malloc(size + 100);
    int head = snprintf(reply, 100, "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\n\r\n", size);
    memset(reply + head, 'r', size);
    begin(JOB, reply);
    w.reply_len = (size_t)head + size;
    w.write_limit = 1000;
    CHECK(relay_one(relay).outcome == RELAY_CLIENT_LEFT);
    CHECK(w.reply_read < RELAY_ABANDONED_BYTES + 10000);
    CHECK(w.dirty == 1);
    free(reply);
}

static void test_stale_bytes_are_not_the_reply(void)
{
    begin(JOB, "HTTP/1.1 500 Old\r\nContent-Length: 0\r\n\r\n");
    w.reply_after = 0; /* already waiting before the request was sent */
    w.reply_once_reset = OK_REPLY;
    CHECK(relay_one(relay).outcome == RELAY_DONE);
    CHECK_STR(got(), OK_REPLY);
    CHECK_STR(took(), JOB);
    CHECK(w.dirty == 1 && w.clean == 1);

    /* A reset that does not help: an error, not somebody else's reply. */
    begin(JOB, "HTTP/1.1 500 Old\r\nContent-Length: 0\r\n\r\n");
    w.reply_after = 0;
    CHECK(relay_one(relay).outcome == RELAY_PRINTER_FAILED);
    CHECK(got_starts("HTTP/1.1 502 "));
    CHECK(w.took_len == 0 && w.clean == 0);
}

static void test_nonsense_reply(void)
{
    begin(JOB, "garbage\r\n\r\n");
    CHECK(relay_one(relay).outcome == RELAY_PRINTER_FAILED);
    CHECK(got_starts("HTTP/1.1 502 "));
    CHECK(w.dirty == 1);

    /* More bytes than the reply said: it is passed on, but the channel is reset. */
    begin(JOB, OK_REPLY "extra");
    relay_result_t r = relay_one(relay);
    CHECK(r.outcome == RELAY_DONE);
    CHECK_STR(got(), OK_REPLY);
    CHECK(w.dirty == 1 && w.clean == 0);
}

static void test_reply_without_a_length(void)
{
    begin(JOB, "HTTP/1.1 200 OK\r\n\r\nsome text");
    relay_result_t r = relay_one(relay);
    CHECK(r.outcome == RELAY_DONE && !r.keep_open);
    CHECK_STR(got(), "HTTP/1.1 200 OK\r\n\r\nsome text");
    CHECK(w.dirty == 1);
}

static void test_bad_requests(void)
{
    begin("nonsense\r\n\r\n", OK_REPLY);
    relay_result_t r = relay_one(relay);
    CHECK(r.outcome == RELAY_BAD_REQUEST && !r.keep_open);
    CHECK(got_starts("HTTP/1.1 400 "));
    CHECK(w.claims == 0);

    static char longhead[6000];
    int n = snprintf(longhead, sizeof(longhead), "GET / HTTP/1.1\r\nX: ");
    memset(longhead + n, 'a', 5500);
    begin(longhead, OK_REPLY);
    CHECK(relay_one(relay).outcome == RELAY_BAD_REQUEST);
    CHECK(got_starts("HTTP/1.1 431 "));

    begin("GET / HT", OK_REPLY);
    CHECK(relay_one(relay).outcome == RELAY_NO_REQUEST);
    CHECK(w.now <= RELAY_HEAD_MS + RELAY_IDLE_MS);
    CHECK(w.got_len == 0 && w.claims == 0);
}

static void test_scan_settings_are_made_readable(void)
{
    begin("POST /eSCL/ScanJobs HTTP/1.1\r\nContent-Type: text/xml\r\nContent-Length: 4\r\n\r\n<a/>", OK_REPLY);
    w.reply_after = 1;
    relay_result_t r = relay_one(relay);
    CHECK(r.outcome == RELAY_DONE && r.keep_open && r.body_bytes == 4);
    CHECK_STR(took(), "POST /eSCL/ScanJobs HTTP/1.1\r\nContent-Type: application/xml\r\nContent-Length: 4\r\n\r\n<a/>");
    CHECK(w.clean == 1);

    /* A head that fits, but no longer does with the longer type. */
    static char big[RELAY_BUFFER_SIZE + 1];
    static const char END[] = "\r\n\r\n";
    memset(big, 'a', RELAY_BUFFER_SIZE);
    int n = snprintf(big, sizeof(big), "POST /eSCL/ScanJobs HTTP/1.1\r\nContent-Type: text/xml\r\nX: ");
    big[n] = 'a';
    memcpy(big + RELAY_BUFFER_SIZE - strlen(END), END, sizeof(END));
    begin(big, OK_REPLY);
    r = relay_one(relay);
    CHECK(r.outcome == RELAY_BAD_REQUEST && !r.keep_open);
    CHECK(got_starts("HTTP/1.1 431 "));
    CHECK(w.claims == 0);
}

int main(void)
{
    relay = malloc(sizeof(*relay));
    test_passes_a_job_and_its_reply();
    test_passes_chunked_both_ways();
    test_second_request_already_in_the_buffer();
    test_big_job();
    test_answers_expect_itself();
    test_drops_interim_replies();
    test_close_is_honoured();
    test_no_printer();
    test_waits_for_a_busy_printer();
    test_job_cut_off_by_the_client();
    test_cut_off_job_is_ended_for_the_printer();
    test_out_of_paper_waits_while_the_client_waits();
    test_printer_unplugged();
    test_refused_job_still_gets_its_reply();
    test_client_leaves_before_the_reply();
    test_stale_bytes_are_not_the_reply();
    test_nonsense_reply();
    test_reply_without_a_length();
    test_bad_requests();
    test_scan_settings_are_made_readable();
    free(relay);
    CHECK_DONE();
}
