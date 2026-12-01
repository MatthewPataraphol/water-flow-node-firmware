#pragma once

#include "acquisition_timing.h"
#include "driver/gptimer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// All APIs, including first ISR registration, belong to the acquisition task.
// Callback and owner run on the SAME core. Only one one-shot alarm is armed.
typedef struct {
    gptimer_handle_t timer;
    TaskHandle_t owner;
    volatile bool armed;
    bool enabled, running;
    volatile uint64_t irq_at, irq_deadline;
} acquisition_clock_t;

esp_err_t acquisition_clock_init(acquisition_clock_t *clock);
void acquisition_clock_close(acquisition_clock_t *clock);
esp_err_t acquisition_clock_now(acquisition_clock_t *clock, uint64_t *now);
esp_err_t acquisition_clock_begin(acquisition_clock_t *clock, uint64_t *first_deadline,
                                 uint32_t period_us, acquisition_stats_t *stats);
esp_err_t acquisition_clock_end(acquisition_clock_t *clock);
acquisition_reason_t acquisition_clock_wait(acquisition_clock_t *clock, uint64_t deadline,
                                           uint64_t window_end, uint32_t period_us,
                                           acquisition_stats_t *stats, esp_err_t *error);
