/* Minimal test helpers for the host tests. */
#pragma once

#include <stdio.h>
#include <string.h>

static int check_failures;
static int check_count;

#define CHECK(cond)                                                          \
    do {                                                                     \
        check_count++;                                                       \
        if (!(cond)) {                                                       \
            check_failures++;                                                \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
        }                                                                    \
    } while (0)

#define CHECK_STR(actual, expected)                                          \
    do {                                                                     \
        const char *check_a = (actual);                                      \
        const char *check_e = (expected);                                    \
        check_count++;                                                       \
        if (strcmp(check_a, check_e) != 0) {                                 \
            check_failures++;                                                \
            printf("FAIL %s:%d: %s\n  expected: %s\n  actual:   %s\n",       \
                   __FILE__, __LINE__, #actual, check_e, check_a);           \
        }                                                                    \
    } while (0)

#define CHECK_DONE()                                                         \
    do {                                                                     \
        printf("%d checks, %d failed\n", check_count, check_failures);       \
        return check_failures ? 1 : 0;                                       \
    } while (0)
