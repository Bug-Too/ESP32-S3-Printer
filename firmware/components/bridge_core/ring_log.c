#include "ring_log.h"

void ring_log_init(ring_log_t *r, char *storage, size_t size)
{
    r->buf = storage;
    r->size = storage ? size : 0;
    r->head = 0;
    r->used = 0;
}

void ring_log_write(ring_log_t *r, const char *data, size_t len)
{
    if (r->size == 0 || data == NULL) {
        return;
    }
    /* Only the last `size` bytes of an oversized write can survive. */
    if (len > r->size) {
        data += len - r->size;
        len = r->size;
    }
    for (size_t i = 0; i < len; i++) {
        r->buf[r->head] = data[i];
        r->head = (r->head + 1) % r->size;
    }
    r->used = (r->used + len > r->size) ? r->size : r->used + len;
}

size_t ring_log_read(const ring_log_t *r, char *out, size_t out_size)
{
    if (r->size == 0 || out == NULL) {
        return 0;
    }
    size_t count = r->used < out_size ? r->used : out_size;
    size_t pos = (r->head + r->size - r->used) % r->size; /* oldest byte */
    for (size_t i = 0; i < count; i++) {
        out[i] = r->buf[pos];
        pos = (pos + 1) % r->size;
    }
    return count;
}
