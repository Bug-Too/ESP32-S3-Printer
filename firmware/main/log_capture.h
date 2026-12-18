/*
 * Keeps the most recent part of the firmware log in memory, so it can be
 * read at /log.txt without a serial cable. The log still goes to the serial
 * port as before.
 */
#pragma once

#include <stddef.h>

#define LOG_CAPTURE_SIZE 8192

/* Call first in app_main, so the start-up lines are kept too. */
void log_capture_start(void);

/* Copies up to `out_size` bytes, oldest first. Returns the bytes copied. No NUL is added. */
size_t log_capture_read(char *out, size_t out_size);
