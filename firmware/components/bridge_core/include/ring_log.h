/*
 * A fixed-size text buffer that keeps the most recent bytes written to it.
 * Used to keep the tail of the firmware log for /log.txt.
 *
 * No locking: the caller serialises access.
 * Plain C with no ESP-IDF includes (tested in firmware/test_host).
 */
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char *buf;
    size_t size;
    size_t head; /* next write position */
    size_t used; /* bytes stored, at most `size` */
} ring_log_t;

void ring_log_init(ring_log_t *r, char *storage, size_t size);

/* Appends `len` bytes. When the buffer is full the oldest bytes are overwritten. */
void ring_log_write(ring_log_t *r, const char *data, size_t len);

/* Copies up to `out_size` bytes, oldest first. Returns the bytes copied. No NUL is added. */
size_t ring_log_read(const ring_log_t *r, char *out, size_t out_size);

#ifdef __cplusplus
}
#endif
