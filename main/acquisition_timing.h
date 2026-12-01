#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    ACQ_OK, ACQ_CLOCK_ERROR, ACQ_NOTIFY_TIMEOUT, ACQ_STALE_NOTIFICATION,
    ACQ_WAKE_LATE, ACQ_ARM_LATE, ACQ_MISSED_SAMPLE, ACQ_READ_DEADLINE, ACQ_SAMPLE_JITTER,
    ACQ_WINDOW_TIMEOUT, ACQ_SPI_ERROR, ACQ_DATA_MISSING, ACQ_DATA_INVALID,
    ACQ_CLASSIFIER_ERROR, ACQ_REASON_COUNT
} acquisition_reason_t;

typedef struct {
    uint64_t sum_us, count;
    uint32_t max_us;
} acquisition_metric_t;

typedef struct {
    uint64_t attempts, valid, invalid, failures[ACQ_REASON_COUNT], stale_drained;
    acquisition_metric_t wake, irq, notification, arm_late, pair, interval_error, fft;
    acquisition_reason_t last_reason;
    unsigned last_samples;
    uint32_t last_acquisition_us;
    float effective_hz;
} acquisition_stats_t;

typedef struct {
    unsigned samples;
    uint64_t first_read[2], previous_read[2], first_pair, last_pair;
} acquisition_window_t;

void acquisition_metric_add(acquisition_metric_t *metric, uint64_t us);
const char *acquisition_reason_name(acquisition_reason_t reason);
bool acquisition_reason_is_overrun(acquisition_reason_t reason);
acquisition_reason_t acquisition_check_wake(uint64_t now, uint64_t deadline,
                                           uint64_t window_end, uint32_t period_us);
acquisition_reason_t acquisition_check_read(acquisition_window_t *window, unsigned sensor,
                                           unsigned index, uint64_t now, uint32_t period_us,
                                           acquisition_metric_t *interval_error);
void acquisition_complete_pair(acquisition_window_t *window, uint64_t now);
void acquisition_finish(acquisition_stats_t *stats, const acquisition_window_t *window,
                        acquisition_reason_t reason, uint32_t elapsed_us);
