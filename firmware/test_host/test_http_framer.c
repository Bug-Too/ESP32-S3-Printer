#include "check.h"
#include "http_framer.h"

static http_head_t h;

static http_head_result_t request(const char *text) { return http_parse_request(text, strlen(text), &h); }
static http_head_result_t reply(const char *text) { return http_parse_reply(text, strlen(text), false, &h); }

static void test_request_heads(void)
{
    const char *get = "GET /eSCL HTTP/1.1\r\nHost: x\r\n\r\nNEXT";
    CHECK(request(get) == HTTP_HEAD_OK);
    CHECK(h.head_len == strlen(get) - 4);
    CHECK(h.body == HTTP_BODY_NONE);
    CHECK(!h.close && !h.is_head && !h.expect_continue);

    CHECK(request("POST / HTTP/1.1\r\ncontent-LENGTH:  12 \r\n\r\n") == HTTP_HEAD_OK);
    CHECK(h.body == HTTP_BODY_LENGTH && h.content_length == 12);

    CHECK(request("POST / HTTP/1.1\r\nContent-Length: 0\r\n\r\n") == HTTP_HEAD_OK);
    CHECK(h.body == HTTP_BODY_NONE);

    CHECK(request("POST / HTTP/1.1\r\nTransfer-Encoding: Chunked\r\n\r\n") == HTTP_HEAD_OK);
    CHECK(h.body == HTTP_BODY_CHUNKED);

    CHECK(request("HEAD / HTTP/1.1\r\n\r\n") == HTTP_HEAD_OK);
    CHECK(h.is_head);

    CHECK(request("POST / HTTP/1.1\r\nExpect: 100-continue\r\nContent-Length: 1\r\n\r\n") == HTTP_HEAD_OK);
    CHECK(h.expect_continue);
}

static void test_connection_header(void)
{
    CHECK(request("GET / HTTP/1.1\r\nConnection: Close\r\n\r\n") == HTTP_HEAD_OK);
    CHECK(h.close);
    CHECK(request("GET / HTTP/1.1\r\nConnection: TE, close\r\n\r\n") == HTTP_HEAD_OK);
    CHECK(h.close);
    CHECK(request("GET / HTTP/1.1\r\nConnection: closely\r\n\r\n") == HTTP_HEAD_OK);
    CHECK(!h.close);
    CHECK(request("GET / HTTP/1.0\r\n\r\n") == HTTP_HEAD_OK);
    CHECK(h.close);
    CHECK(request("GET / HTTP/1.0\r\nConnection: Keep-Alive\r\n\r\n") == HTTP_HEAD_OK);
    CHECK(!h.close);
}

static void test_incomplete_and_bad_heads(void)
{
    const char *whole = "POST / HTTP/1.1\r\nContent-Length: 5\r\n\r\n";
    for (size_t n = 0; n < strlen(whole); n++) {
        CHECK(http_parse_request(whole, n, &h) == HTTP_HEAD_INCOMPLETE);
    }
    CHECK(request("hello\r\n\r\n") == HTTP_HEAD_BAD);
    CHECK(request("GET / HTTP/2.0\r\n\r\n") == HTTP_HEAD_BAD);
    CHECK(request("POST / HTTP/1.1\r\nContent-Length: abc\r\n\r\n") == HTTP_HEAD_BAD);
    CHECK(request("POST / HTTP/1.1\r\nContent-Length: -1\r\n\r\n") == HTTP_HEAD_BAD);
    CHECK(request("POST / HTTP/1.1\r\nContent-Length:\r\n\r\n") == HTTP_HEAD_BAD);
    CHECK(request("POST / HTTP/1.1\r\nContent-Length: 99999999999999999999\r\n\r\n") == HTTP_HEAD_BAD);
    /* Two different lengths, or a length and chunks: the end is ambiguous. */
    CHECK(request("POST / HTTP/1.1\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\n") == HTTP_HEAD_BAD);
    CHECK(request("POST / HTTP/1.1\r\nContent-Length: 1\r\nTransfer-Encoding: chunked\r\n\r\n") == HTTP_HEAD_BAD);
    CHECK(request("POST / HTTP/1.1\r\nTransfer-Encoding: gzip\r\n\r\n") == HTTP_HEAD_BAD);
    CHECK(request("GET / HTTP/1.1\r\nno colon here\r\n\r\n") == HTTP_HEAD_BAD);
    CHECK(request("GET / HTTP/1.1\r\nContent-Length : 5\r\n\r\n") == HTTP_HEAD_BAD);
    CHECK(reply("HTTP/1.1 xx OK\r\n\r\n") == HTTP_HEAD_BAD);
}

static void test_reply_heads(void)
{
    CHECK(reply("HTTP/1.1 200 OK\r\nContent-Length: 7\r\n\r\n") == HTTP_HEAD_OK);
    CHECK(h.status == 200 && h.body == HTTP_BODY_LENGTH && h.content_length == 7);
    CHECK(reply("HTTP/1.1 200\r\nContent-Length: 7\r\n\r\n") == HTTP_HEAD_OK);
    CHECK(h.status == 200);
    /* A reply may carry both; chunks win (RFC 9112). */
    CHECK(reply("HTTP/1.1 200 OK\r\nContent-Length: 7\r\nTransfer-Encoding: chunked\r\n\r\n") == HTTP_HEAD_OK);
    CHECK(h.body == HTTP_BODY_CHUNKED);
    CHECK(reply("HTTP/1.1 200 OK\r\n\r\n") == HTTP_HEAD_OK);
    CHECK(h.body == HTTP_BODY_UNTIL_CLOSE);
    CHECK(reply("HTTP/1.1 204 No Content\r\n\r\n") == HTTP_HEAD_OK);
    CHECK(h.body == HTTP_BODY_NONE);
    CHECK(reply("HTTP/1.1 304 Not Modified\r\nContent-Length: 9\r\n\r\n") == HTTP_HEAD_OK);
    CHECK(h.body == HTTP_BODY_NONE);
    CHECK(reply("HTTP/1.1 100 Continue\r\n\r\n") == HTTP_HEAD_OK);
    CHECK(h.status == 100 && h.body == HTTP_BODY_NONE);

    const char *text = "HTTP/1.1 200 OK\r\nContent-Length: 7\r\n\r\n";
    CHECK(http_parse_reply(text, strlen(text), true, &h) == HTTP_HEAD_OK);
    CHECK(h.body == HTTP_BODY_NONE);
}

static void test_clean_request(void)
{
    const char *in = "POST /ipp/print HTTP/1.1\r\nHost: b:631\r\nConnection: close\r\nEXPECT: 100-continue\r\n"
                     "Keep-Alive: 5\r\nProxy-Connection: x\r\nUpgrade: TLS/1.2\r\nContent-Length: 3\r\n\r\nabc";
    char out[256];
    CHECK(request(in) == HTTP_HEAD_OK);
    size_t n = http_clean_request(in, &h, out, sizeof(out));
    out[n] = '\0';
    CHECK_STR(out, "POST /ipp/print HTTP/1.1\r\nHost: b:631\r\nContent-Length: 3\r\n\r\n");
}

/* What the printer gets for a request with these first two lines. */
static const char *cleaned(const char *first_line, const char *type)
{
    static char in[256], out[256];
    snprintf(in, sizeof(in), "%s HTTP/1.1\r\nHost: b\r\n%s\r\nContent-Length: 3\r\n\r\n", first_line, type);
    CHECK(request(in) == HTTP_HEAD_OK);
    out[http_clean_request(in, &h, out, sizeof(out) - 1)] = '\0';
    return out;
}

static void test_scan_settings_get_the_type_the_printer_reads(void)
{
    static const char WANTED[] =
        "POST /eSCL/ScanJobs HTTP/1.1\r\nHost: b\r\nContent-Type: application/xml\r\nContent-Length: 3\r\n\r\n";
    CHECK_STR(cleaned("POST /eSCL/ScanJobs", "Content-Type: text/xml"), WANTED);
    CHECK_STR(cleaned("POST /eSCL/ScanJobs", "content-type:TEXT/XML; charset=utf-8"), WANTED);
    CHECK_STR(cleaned("POST /eSCL/ScanJobs", "Content-Type: application/xml"), WANTED);

    /* Everything else stays as it came. */
    CHECK(strstr(cleaned("POST /eSCL/ScanJobs", "Content-Type: text/xmlish"), "text/xmlish") != NULL);
    CHECK(strstr(cleaned("POST /ipp/print", "Content-Type: text/xml"), "text/xml") != NULL);
    CHECK(strstr(cleaned("POST /eSCL/ScanJobsX", "Content-Type: text/xml"), "text/xml") != NULL);
    CHECK(strstr(cleaned("PUT /eSCL/ScanJobs", "Content-Type: text/xml"), "text/xml") != NULL);
}

static void test_clean_request_needs_room(void)
{
    const char *in = "POST /eSCL/ScanJobs HTTP/1.1\r\nContent-Type: text/xml\r\n\r\n";
    char out[128];
    CHECK(request(in) == HTTP_HEAD_OK);
    size_t needed = http_clean_request(in, &h, out, sizeof(out));
    CHECK(needed == strlen(in) + strlen("application") - strlen("text"));
    CHECK(http_clean_request(in, &h, out, needed) == needed);
    out[needed - 1] = '#';
    CHECK(http_clean_request(in, &h, out, needed - 1) == 0);
    CHECK(out[needed - 1] == '#');
}

static http_body_t start(http_body_kind_t kind, uint64_t length)
{
    http_head_t head = {.body = kind, .content_length = length};
    http_body_t body;
    http_body_start(&body, &head);
    return body;
}

static void test_length_body(void)
{
    http_body_t b = start(HTTP_BODY_NONE, 0);
    CHECK(b.done);
    b = start(HTTP_BODY_LENGTH, 5);
    CHECK(!b.done);
    CHECK(http_body_feed(&b, (const uint8_t *)"abc", 3) == 3);
    CHECK(!b.done);
    CHECK(http_body_feed(&b, (const uint8_t *)"deNEXT", 6) == 2);
    CHECK(b.done);
    CHECK(http_body_feed(&b, (const uint8_t *)"NEXT", 4) == 0);

    b = start(HTTP_BODY_UNTIL_CLOSE, 0);
    CHECK(http_body_feed(&b, (const uint8_t *)"abc", 3) == 3);
    CHECK(!b.done);
}

static void test_chunked_body_in_any_split(void)
{
    const char *wire = "4\r\nWiki\r\nA;note=\"x\"\r\n0123456789\r\n0\r\nTrailer: v\r\n\r\nNEXT";
    const size_t total = strlen(wire);
    const size_t body_len = total - 4;
    for (size_t step = 1; step <= total; step++) {
        http_body_t b = start(HTTP_BODY_CHUNKED, 0);
        size_t pos = 0;
        while (pos < total && !b.done) {
            size_t n = total - pos < step ? total - pos : step;
            size_t used = http_body_feed(&b, (const uint8_t *)wire + pos, n);
            pos += used;
            if (used < n) {
                break;
            }
        }
        CHECK(b.done && !b.bad);
        CHECK(pos == body_len);
    }
}

static void test_bad_chunks(void)
{
    static const char *const BAD[] = {"xyz\r\n", "\r\n", "3\r\nabcdef", "11111111111111111\r\n", "3\nabc", ";x\r\n"};
    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++) {
        http_body_t b = start(HTTP_BODY_CHUNKED, 0);
        http_body_feed(&b, (const uint8_t *)BAD[i], strlen(BAD[i]));
        CHECK(b.bad && !b.done);
    }
}

/* Cut a body off after every possible byte: the filler must bring it to its exact end. */
static void check_finish(http_body_kind_t kind, const char *wire)
{
    const size_t total = strlen(wire);
    for (size_t cut = 0; cut < total; cut++) {
        for (size_t step = 1; step < 9; step++) {
            http_body_t b = start(kind, total);
            http_body_t reader = b;
            uint8_t fill[8];
            CHECK(http_body_feed(&b, (const uint8_t *)wire, cut) == cut);
            http_body_feed(&reader, (const uint8_t *)wire, cut);
            for (int rounds = 0; !b.done && rounds < 100; rounds++) {
                size_t n = http_body_finish(&b, fill, step);
                CHECK(n > 0 && n <= step);
                CHECK(!reader.done && http_body_feed(&reader, fill, n) == n && !reader.bad);
            }
            CHECK(b.done && reader.done);
            CHECK(http_body_finish(&b, fill, step) == 0);
        }
    }
}

static void test_finishes_a_cut_off_body(void)
{
    check_finish(HTTP_BODY_LENGTH, "0123456789");
    check_finish(HTTP_BODY_CHUNKED, "5\r\nhello\r\n1a;x=y\r\nabcdefghijklmnopqrstuvwxyz\r\n0\r\nT: v\r\n\r\n");
}

int main(void)
{
    test_request_heads();
    test_connection_header();
    test_incomplete_and_bad_heads();
    test_reply_heads();
    test_clean_request();
    test_scan_settings_get_the_type_the_printer_reads();
    test_clean_request_needs_room();
    test_length_body();
    test_chunked_body_in_any_split();
    test_bad_chunks();
    test_finishes_a_cut_off_body();
    CHECK_DONE();
}
