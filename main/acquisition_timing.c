#include "acquisition_timing.h"

void acquisition_metric_add(acquisition_metric_t *m, uint64_t us)
{
    m->sum_us += us;
    ++m->count;
    if (us > m->max_us) m->max_us = us > UINT32_MAX ? UINT32_MAX : (uint32_t)us;
}

const char *acquisition_reason_name(acquisition_reason_t reason)
{
    const char *names[] = {"ok", "clock_api", "notify_timeout", "stale_notification",
        "wake_late", "arm_late", "missed_sample", "read_deadline", "sample_jitter", "window_timeout",
        "spi_error", "data_missing", "data_invalid", "classifier_error"};
    return (unsigned)reason < ACQ_REASON_COUNT ? names[reason] : "unknown";
}

bool acquisition_reason_is_overrun(acquisition_reason_t r)
{
    return r >= ACQ_NOTIFY_TIMEOUT && r <= ACQ_WINDOW_TIMEOUT;
}

acquisition_reason_t acquisition_check_wake(uint64_t now, uint64_t deadline,
                                           uint64_t window_end, uint32_t period)
{
    if (now >= window_end) return ACQ_WINDOW_TIMEOUT;
    if (now < deadline) return ACQ_STALE_NOTIFICATION;
    if (now - deadline >= period) return ACQ_MISSED_SAMPLE;
    return now - deadline > period / 4 ? ACQ_WAKE_LATE : ACQ_OK;
}

static uint64_t distance(uint64_t a, uint64_t b) { return a > b ? a - b : b - a; }

acquisition_reason_t acquisition_check_read(acquisition_window_t *w, unsigned sensor,
                                           unsigned index, uint64_t now, uint32_t period,
                                           acquisition_metric_t *metric)
{
    if (!index) w->first_read[sensor] = now;
    else {
        uint64_t interval_error = distance(now, w->previous_read[sensor] + period);
        uint64_t phase_error = distance(now, w->first_read[sensor] + (uint64_t)index * period);
        acquisition_metric_add(metric, interval_error);
        if (interval_error > period / 4 || phase_error > period / 4) return ACQ_SAMPLE_JITTER;
    }
    w->previous_read[sensor] = now;
    return ACQ_OK;
}

void acquisition_complete_pair(acquisition_window_t *w, uint64_t now)
{
    if (!w->samples) w->first_pair = now;
    w->last_pair = now;
    ++w->samples;
}

void acquisition_finish(acquisition_stats_t *s, const acquisition_window_t *w,
                        acquisition_reason_t reason, uint32_t elapsed_us)
{
    ++s->attempts;
    s->last_reason = reason;
    s->last_samples = w->samples;
    s->last_acquisition_us = elapsed_us;
    s->effective_hz = w->samples > 1 && w->last_pair > w->first_pair
        ? (float)((w->samples - 1) * 1000000.0 / (w->last_pair - w->first_pair)) : 0;
    if (reason == ACQ_OK) ++s->valid;
    else { ++s->invalid; ++s->failures[reason]; }
}
