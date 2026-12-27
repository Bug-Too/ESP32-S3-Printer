#include "http_framer.h"

#include <string.h>

/* ---- Heads ---- */

typedef struct {
    const char *text;
    size_t len;
} span_t;

static char lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static bool is_blank(char c)
{
    return c == ' ' || c == '\t';
}

/* `word` must be lower case. */
static bool span_is(span_t s, const char *word)
{
    if (s.len != strlen(word)) {
        return false;
    }
    for (size_t i = 0; i < s.len; i++) {
        if (lower(s.text[i]) != word[i]) {
            return false;
        }
    }
    return true;
}

static span_t trim(span_t s)
{
    while (s.len > 0 && is_blank(s.text[0])) {
        s.text++;
        s.len--;
    }
    while (s.len > 0 && is_blank(s.text[s.len - 1])) {
        s.len--;
    }
    return s;
}

/* True if the comma-separated list contains `word`. */
static bool list_has(span_t list, const char *word)
{
    size_t start = 0;
    for (size_t i = 0; i <= list.len; i++) {
        if (i == list.len || list.text[i] == ',') {
            span_t item = {list.text + start, i - start};
            if (span_is(trim(item), word)) {
                return true;
            }
            start = i + 1;
        }
    }
    return false;
}

/* Bytes up to and including the first blank line, or 0 if there is none yet. */
static size_t find_head_end(const char *data, size_t len)
{
    for (size_t i = 3; i < len; i++) {
        if (data[i] == '\n' && data[i - 1] == '\r' && data[i - 2] == '\n' && data[i - 3] == '\r') {
            return i + 1;
        }
    }
    return 0;
}

/* The line at `*pos` without its CRLF. Moves `*pos` past it. The head ends in CRLF CRLF. */
static span_t next_line(const char *data, size_t head_len, size_t *pos)
{
    size_t start = *pos;
    size_t i = start;
    while (i + 1 < head_len && !(data[i] == '\r' && data[i + 1] == '\n')) {
        i++;
    }
    *pos = i + 2;
    return (span_t){data + start, i - start};
}

static bool split_header(span_t line, span_t *name, span_t *value)
{
    const char *colon = memchr(line.text, ':', line.len);
    if (colon == NULL || colon == line.text) {
        return false;
    }
    *name = (span_t){line.text, (size_t)(colon - line.text)};
    /* Also refuses a header folded over two lines, which starts with a blank. */
    if (is_blank(name->text[0]) || is_blank(name->text[name->len - 1])) {
        return false;
    }
    *value = trim((span_t){colon + 1, line.len - name->len - 1});
    return true;
}

static bool parse_number(span_t s, uint64_t *out)
{
    uint64_t n = 0;
    if (s.len == 0) {
        return false;
    }
    for (size_t i = 0; i < s.len; i++) {
        if (s.text[i] < '0' || s.text[i] > '9') {
            return false;
        }
        unsigned digit = (unsigned)(s.text[i] - '0');
        if (n > (UINT64_MAX - digit) / 10) {
            return false;
        }
        n = n * 10 + digit;
    }
    *out = n;
    return true;
}

typedef struct {
    bool has_length;
    bool has_encoding;
    bool chunked;
    bool keep_alive;
} framing_t;

/* Reads every header line after the first line. False if the message's end would be in doubt. */
static bool read_headers(const char *data, size_t pos, http_head_t *out, framing_t *framing)
{
    for (;;) {
        span_t line = next_line(data, out->head_len, &pos);
        if (line.len == 0) {
            return true;
        }
        span_t name, value;
        if (!split_header(line, &name, &value)) {
            return false;
        }
        if (span_is(name, "content-length")) {
            uint64_t n;
            if (!parse_number(value, &n) || (framing->has_length && n != out->content_length)) {
                return false;
            }
            framing->has_length = true;
            out->content_length = n;
        } else if (span_is(name, "transfer-encoding")) {
            framing->has_encoding = true;
            framing->chunked = span_is(value, "chunked");
        } else if (span_is(name, "connection")) {
            out->close = out->close || list_has(value, "close");
            framing->keep_alive = framing->keep_alive || list_has(value, "keep-alive");
        } else if (span_is(name, "expect")) {
            out->expect_continue = span_is(value, "100-continue");
        }
    }
}

/* `version` is "HTTP/1.x". Fills in what the headers say about the connection. */
static bool read_head(const char *data, size_t first_line_end, span_t version, http_head_t *out,
                      framing_t *framing)
{
    if (version.len != 8 || memcmp(version.text, "HTTP/1.", 7) != 0) {
        return false;
    }
    if (!read_headers(data, first_line_end, out, framing)) {
        return false;
    }
    if (version.text[7] == '0' && !framing->keep_alive) {
        out->close = true;
    }
    return !framing->has_encoding || framing->chunked;
}

http_head_result_t http_parse_request(const char *data, size_t len, http_head_t *out)
{
    memset(out, 0, sizeof(*out));
    out->head_len = find_head_end(data, len);
    if (out->head_len == 0) {
        return HTTP_HEAD_INCOMPLETE;
    }
    size_t pos = 0;
    span_t line = next_line(data, out->head_len, &pos);
    if (line.len < 9 || line.text[line.len - 9] != ' ') {
        return HTTP_HEAD_BAD;
    }
    framing_t framing = {0};
    span_t version = {line.text + line.len - 8, 8};
    if (!read_head(data, pos, version, out, &framing) ||
        (framing.has_encoding && framing.has_length)) {
        return HTTP_HEAD_BAD;
    }
    out->is_head = line.len > 5 && memcmp(line.text, "HEAD ", 5) == 0;
    if (framing.chunked) {
        out->body = HTTP_BODY_CHUNKED;
    } else {
        out->body = out->content_length > 0 ? HTTP_BODY_LENGTH : HTTP_BODY_NONE;
    }
    return HTTP_HEAD_OK;
}

http_head_result_t http_parse_reply(const char *data, size_t len, bool to_head, http_head_t *out)
{
    memset(out, 0, sizeof(*out));
    out->head_len = find_head_end(data, len);
    if (out->head_len == 0) {
        return HTTP_HEAD_INCOMPLETE;
    }
    size_t pos = 0;
    span_t line = next_line(data, out->head_len, &pos);
    uint64_t status;
    if (line.len < 12 || line.text[8] != ' ' || (line.len > 12 && line.text[12] != ' ') ||
        !parse_number((span_t){line.text + 9, 3}, &status)) {
        return HTTP_HEAD_BAD;
    }
    framing_t framing = {0};
    if (!read_head(data, pos, (span_t){line.text, 8}, out, &framing)) {
        return HTTP_HEAD_BAD;
    }
    out->status = (int)status;
    if (to_head || status < 200 || status == 204 || status == 304) {
        out->body = HTTP_BODY_NONE;
    } else if (framing.chunked) {
        out->body = HTTP_BODY_CHUNKED;
    } else if (framing.has_length) {
        out->body = out->content_length > 0 ? HTTP_BODY_LENGTH : HTTP_BODY_NONE;
    } else {
        out->body = HTTP_BODY_UNTIL_CLOSE;
    }
    return HTTP_HEAD_OK;
}

/* The request that starts a scan. Its body holds the scan settings. */
static bool starts_a_scan(const char *data, size_t head_len)
{
    static const char START[] = "POST /eSCL/ScanJobs ";
    return head_len >= sizeof(START) - 1 && memcmp(data, START, sizeof(START) - 1) == 0;
}

/* "text/xml", with or without a "; charset=..." after it. */
static bool is_text_xml(span_t value)
{
    const char *semicolon = memchr(value.text, ';', value.len);
    if (semicolon != NULL) {
        value.len = (size_t)(semicolon - value.text);
    }
    return span_is(trim(value), "text/xml");
}

size_t http_clean_request(const char *data, const http_head_t *head, char *out, size_t size)
{
    static const char SCAN_TYPE[] = "Content-Type: application/xml\r\n";
    static const char *const DROPPED[] = {"connection", "keep-alive", "proxy-connection", "upgrade",
                                          "expect"};
    bool scan = starts_a_scan(data, head->head_len);
    size_t written = 0;
    size_t pos = 0;
    while (pos < head->head_len) {
        size_t start = pos;
        span_t line = next_line(data, head->head_len, &pos);
        span_t name, value;
        bool drop = false;
        const char *kept = data + start;
        size_t kept_len = pos - start;
        if (start > 0 && split_header(line, &name, &value)) {
            for (size_t i = 0; i < sizeof(DROPPED) / sizeof(DROPPED[0]); i++) {
                drop = drop || span_is(name, DROPPED[i]);
            }
            if (scan && span_is(name, "content-type") && is_text_xml(value)) {
                kept = SCAN_TYPE;
                kept_len = sizeof(SCAN_TYPE) - 1;
            }
        }
        if (!drop) {
            if (kept_len > size - written) {
                return 0;
            }
            memcpy(out + written, kept, kept_len);
            written += kept_len;
        }
    }
    return written;
}

/* ---- Bodies ---- */

enum { SIZE_DIGITS, SIZE_REST, SIZE_LF, DATA, DATA_CR, DATA_LF, TRAILER, TRAILER_LF };

void http_body_start(http_body_t *body, const http_head_t *head)
{
    memset(body, 0, sizeof(*body));
    body->kind = head->body;
    body->left = head->body == HTTP_BODY_LENGTH ? head->content_length : 0;
    body->state = SIZE_DIGITS;
    body->line_empty = true;
    body->done = head->body == HTTP_BODY_NONE;
}

static int hex_digit(char c)
{
    c = lower(c);
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    return (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
}

/* One byte of chunk framing (everything except the chunks' own data). */
static void feed_framing_byte(http_body_t *b, char c)
{
    switch (b->state) {
    case SIZE_DIGITS: {
        int digit = hex_digit(c);
        if (digit >= 0 && b->left <= UINT64_MAX >> 4) {
            b->left = (b->left << 4) | (unsigned)digit;
            b->any_digit = true;
        } else if (digit >= 0 || !b->any_digit) {
            b->bad = true;
        } else if (c == '\r') {
            b->state = SIZE_LF;
        } else if (c == ';' || is_blank(c)) {
            b->state = SIZE_REST;
        } else {
            b->bad = true;
        }
        break;
    }
    case SIZE_REST:
        if (c == '\r') {
            b->state = SIZE_LF;
        }
        break;
    case SIZE_LF:
        b->bad = c != '\n';
        b->state = b->left > 0 ? DATA : TRAILER;
        break;
    case DATA_CR:
        b->bad = c != '\r';
        b->state = DATA_LF;
        break;
    case DATA_LF:
        b->bad = c != '\n';
        b->state = SIZE_DIGITS;
        b->any_digit = false;
        break;
    case TRAILER:
        if (c == '\r') {
            b->state = TRAILER_LF;
        } else {
            b->line_empty = false;
        }
        break;
    case TRAILER_LF:
        b->bad = c != '\n';
        b->done = !b->bad && b->line_empty;
        b->line_empty = true;
        b->state = TRAILER;
        break;
    default:
        b->bad = true;
        break;
    }
}

static size_t take(http_body_t *b, size_t available)
{
    size_t n = b->left < available ? (size_t)b->left : available;
    b->left -= n;
    return n;
}

size_t http_body_feed(http_body_t *b, const uint8_t *data, size_t len)
{
    if (b->done || b->bad) {
        return 0;
    }
    if (b->kind == HTTP_BODY_UNTIL_CLOSE) {
        return len;
    }
    if (b->kind == HTTP_BODY_LENGTH) {
        size_t n = take(b, len);
        b->done = b->left == 0;
        return n;
    }
    size_t pos = 0;
    while (pos < len && !b->done && !b->bad) {
        if (b->state == DATA) {
            pos += take(b, len - pos);
            if (b->left == 0) {
                b->state = DATA_CR;
            }
        } else {
            feed_framing_byte(b, (char)data[pos++]);
        }
    }
    return pos;
}

size_t http_body_finish(http_body_t *b, uint8_t *buf, size_t size)
{
    size_t len = 0;
    while (len < size && !b->done && !b->bad && b->kind != HTTP_BODY_UNTIL_CLOSE) {
        size_t n = 1;
        if (b->kind == HTTP_BODY_LENGTH || b->state == DATA) {
            n = b->left < size - len ? (size_t)b->left : size - len;
            memset(buf + len, 0xff, n);
        } else if (b->state == SIZE_DIGITS && !b->any_digit) {
            buf[len] = '0'; /* the last chunk */
        } else if (b->state == SIZE_LF || b->state == DATA_LF || b->state == TRAILER_LF) {
            buf[len] = '\n';
        } else {
            buf[len] = '\r';
        }
        http_body_feed(b, buf + len, n);
        len += n;
    }
    return len;
}
