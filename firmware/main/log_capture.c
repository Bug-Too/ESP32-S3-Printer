#include "log_capture.h"

#include <stdarg.h>
#include <stdio.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "ring_log.h"

/* A capture that cannot get the lock this quickly is skipped. Logging must never hang a task. */
#define LOCK_WAIT_TICKS pdMS_TO_TICKS(20)

static char s_storage[LOG_CAPTURE_SIZE];
static ring_log_t s_ring;
static SemaphoreHandle_t s_lock;
static vprintf_like_t s_serial_vprintf = vprintf;

/* One log line at a time is formatted here, under s_lock, to keep it off the callers' stacks. */
static char s_line[256];

static bool can_take_lock(void)
{
    return s_lock != NULL && !xPortInIsrContext() &&
           xTaskGetSchedulerState() == taskSCHEDULER_RUNNING;
}

static int capture_vprintf(const char *format, va_list args)
{
    if (can_take_lock() && xSemaphoreTake(s_lock, LOCK_WAIT_TICKS) == pdTRUE) {
        va_list copy;
        va_copy(copy, args);
        int len = vsnprintf(s_line, sizeof(s_line), format, copy);
        va_end(copy);
        if (len >= (int)sizeof(s_line)) {
            /* Too long to keep whole: end the kept part cleanly. */
            len = sizeof(s_line) - 1;
            s_line[len - 1] = '\n';
        }
        if (len > 0) {
            ring_log_write(&s_ring, s_line, (size_t)len);
        }
        xSemaphoreGive(s_lock);
    }
    return s_serial_vprintf(format, args);
}

void log_capture_start(void)
{
    if (s_lock != NULL) {
        return;
    }
    ring_log_init(&s_ring, s_storage, sizeof(s_storage));
    s_lock = xSemaphoreCreateMutex();
    configASSERT(s_lock);
    s_serial_vprintf = esp_log_set_vprintf(capture_vprintf);
}

size_t log_capture_read(char *out, size_t out_size)
{
    if (s_lock == NULL) {
        return 0;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t copied = ring_log_read(&s_ring, out, out_size);
    xSemaphoreGive(s_lock);
    return copied;
}
