/* Host tests for ring_log.c. */
#include "check.h"
#include "ring_log.h"

static void empty_reads_nothing(void)
{
    char storage[8];
    char out[8] = "zzzzzzz";
    ring_log_t r;
    ring_log_init(&r, storage, sizeof(storage));
    CHECK(ring_log_read(&r, out, sizeof(out)) == 0);
    CHECK(out[0] == 'z');
}

static void keeps_everything_that_fits(void)
{
    char storage[8];
    char out[16] = {0};
    ring_log_t r;
    ring_log_init(&r, storage, sizeof(storage));
    ring_log_write(&r, "abc", 3);
    ring_log_write(&r, "def", 3);
    CHECK(ring_log_read(&r, out, sizeof(out)) == 6);
    CHECK(memcmp(out, "abcdef", 6) == 0);
}

static void overwrites_oldest(void)
{
    char storage[8];
    char out[16] = {0};
    ring_log_t r;
    ring_log_init(&r, storage, sizeof(storage));
    ring_log_write(&r, "abcdef", 6);
    ring_log_write(&r, "ghij", 4);
    CHECK(ring_log_read(&r, out, sizeof(out)) == 8);
    CHECK(memcmp(out, "cdefghij", 8) == 0);

    /* Reading does not consume: a second read gives the same bytes. */
    memset(out, 0, sizeof(out));
    CHECK(ring_log_read(&r, out, sizeof(out)) == 8);
    CHECK(memcmp(out, "cdefghij", 8) == 0);
}

static void write_larger_than_buffer(void)
{
    char storage[8];
    char out[16] = {0};
    ring_log_t r;
    ring_log_init(&r, storage, sizeof(storage));
    ring_log_write(&r, "xy", 2);
    ring_log_write(&r, "0123456789ABCDEFGHIJ", 20);
    CHECK(ring_log_read(&r, out, sizeof(out)) == 8);
    CHECK(memcmp(out, "CDEFGHIJ", 8) == 0);

    ring_log_write(&r, "kl", 2);
    CHECK(ring_log_read(&r, out, sizeof(out)) == 8);
    CHECK(memcmp(out, "EFGHIJkl", 8) == 0);
}

static void partial_read(void)
{
    char storage[8];
    char out[4] = "zzz";
    ring_log_t r;
    ring_log_init(&r, storage, sizeof(storage));
    ring_log_write(&r, "abcdef", 6);
    CHECK(ring_log_read(&r, out, 3) == 3);
    CHECK(memcmp(out, "abc", 3) == 0);
    CHECK(out[3] == '\0');
}

static void zero_size_is_safe(void)
{
    char out[4] = "zzz";
    ring_log_t r;
    ring_log_init(&r, NULL, 0);
    ring_log_write(&r, "abc", 3);
    CHECK(ring_log_read(&r, out, sizeof(out)) == 0);
    CHECK(out[0] == 'z');

    /* Storage given but size 0, and a NULL data pointer. */
    char storage[1];
    ring_log_init(&r, storage, 0);
    ring_log_write(&r, "abc", 3);
    ring_log_write(&r, NULL, 3);
    CHECK(ring_log_read(&r, out, sizeof(out)) == 0);
}

int main(void)
{
    empty_reads_nothing();
    keeps_everything_that_fits();
    overwrites_oldest();
    write_larger_than_buffer();
    partial_read();
    zero_size_is_safe();
    CHECK_DONE();
}
