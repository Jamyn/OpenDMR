#ifndef STUBS_H
#define STUBS_H
#include <stdbool.h>
#include <stdint.h>
typedef uint32_t TickType_t;
#define portTICK_PERIOD_MS 1
#define TIMER_CURRENT(n) 0u
#define TIMER_LOADCOUNT(n) 1u
static inline TickType_t xTaskGetTickCount(void) { return 0; }
static inline uint32_t systime_get_us(void) { return 0; }
static inline void p25_ev_log(int e, uint16_t a) { (void)e; (void)a; }
static inline void rx_capture_frame(const uint8_t *f, int e) { (void)f; (void)e; }
static inline void rx_capture_new_call(void) {}
#endif
