// The radio task tests' checks, call log and fake clock / task. It defines the FreeRTOS fakes, so one .c of a
// program includes it.
#ifndef RADIO_TASK_FAKES_H
#define RADIO_TASK_FAKES_H

#include <setjmp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"

static int failures;

static void check(bool ok, const char *fmt, ...)
{
    va_list ap;

    if (ok) {
        return;
    }
    va_start(ap, fmt);
    printf("FAIL ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
    failures++;
}

#define LOG_LINES 8192
static char log_lines[LOG_LINES][48];
static int log_n;
static bool log_full;

static void ev(const char *fmt, ...)
{
    va_list ap;

    if (log_n >= LOG_LINES) {
        log_full = true;
        return;
    }
    va_start(ap, fmt);
    vsnprintf(log_lines[log_n++], sizeof(log_lines[0]), fmt, ap);
    va_end(ap);
}

static void log_reset(void)
{
    check(!log_full, "the call log overflowed");
    log_n = 0;
    log_full = false;
}

static int find_from(const char *line, int from)
{
    for (int i = from; i < log_n; i++) {
        if (strcmp(log_lines[i], line) == 0) {
            return i;
        }
    }
    return -1;
}

static bool has(const char *fmt, ...)
{
    char line[48];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    return find_from(line, 0) >= 0;
}

static int count(const char *line)
{
    int n = 0;

    for (int i = 0; i < log_n; i++) {
        n += (strcmp(log_lines[i], line) == 0);
    }
    return n;
}

static int count_prefix(const char *prefix)
{
    int n = 0;

    for (int i = 0; i < log_n; i++) {
        n += (strncmp(log_lines[i], prefix, strlen(prefix)) == 0);
    }
    return n;
}

static void dump_log(void)
{
    printf("  log:");
    for (int i = 0; i < log_n; i++) {
        printf(" %s", log_lines[i]);
    }
    printf("\n");
}

// Each line found after the one before it
static void expect_order(const char *label, const char *const *lines, int n)
{
    int at = 0;

    for (int i = 0; i < n; i++) {
        int found = find_from(lines[i], at);

        if (found < 0) {
            check(false, "%s: %s missing or out of order", label, lines[i]);
            dump_log();
            return;
        }
        at = found + 1;
    }
}
#define ORDER(label, ...) \
    expect_order(label, (const char *const[]){__VA_ARGS__}, \
                 (int)(sizeof((const char *const[]){__VA_ARGS__}) / sizeof(const char *)))

/* The clock (1 ms ticks) and the task */

static TickType_t now = 100000;
static TaskFunction_t task_fn;
static int task_handle;
static bool notified;
static int notifies;
static int passes_left;
static jmp_buf task_exit;

TickType_t xTaskGetTickCount(void) { return now; }
uint32_t systime_get_ms(void) { return now; }

void vTaskDelay(const TickType_t ticks)
{
    ev("delay(%u)", (unsigned)ticks);
    now += ticks;
}

TaskHandle_t xTaskCreateStatic(TaskFunction_t code, const char *const name, const configSTACK_DEPTH_TYPE depth,
                               void *const parameters, UBaseType_t priority, StackType_t *const stack,
                               StaticTask_t *const tcb)
{
    (void)name, (void)depth, (void)parameters, (void)priority, (void)stack, (void)tcb;
    task_fn = code;
    return (TaskHandle_t)&task_handle;
}

BaseType_t xTaskGenericNotify(TaskHandle_t task, UBaseType_t index, uint32_t value, eNotifyAction action,
                              uint32_t *previous)
{
    (void)task, (void)index, (void)value, (void)action, (void)previous;
    notified = true;
    notifies++;
    return pdPASS;
}

// The task's wait: at once when woken, else its timeout goes by; out of the task once the passes asked are done
uint32_t ulTaskGenericNotifyTake(UBaseType_t index, BaseType_t clear, TickType_t ticks)
{
    (void)index, (void)clear;
    if (passes_left == 0) {
        longjmp(task_exit, 1);
    }
    passes_left--;
    if (notified) {
        notified = false;
        return 1;
    }
    now += ticks;
    return 0;
}

static void run_task(void)
{
    if (setjmp(task_exit) == 0) {
        task_fn(NULL);
    }
}

// n wakes of the radio task
static void passes(int n)
{
    passes_left = n;
    run_task();
}

#endif
