#include "acquisition_clock.h"
#include "esp_attr.h"

static bool IRAM_ATTR alarm_fired(gptimer_handle_t timer,
                                  const gptimer_alarm_event_data_t *event, void *arg)
{
    (void)timer;
    acquisition_clock_t *c = arg;
    if (!c->armed) return false;
    c->armed = false;
    c->irq_at = event->count_value;
    c->irq_deadline = event->alarm_value;
    BaseType_t woken = pdFALSE;
    xTaskNotifyFromISR(c->owner, (uint32_t)event->alarm_value, eSetValueWithOverwrite, &woken);
    return woken == pdTRUE;
}

void acquisition_clock_close(acquisition_clock_t *c)
{
    if (!c->timer) return;
    c->armed = false;
    if (c->running) gptimer_stop(c->timer);
    if (c->enabled) gptimer_disable(c->timer);
    gptimer_del_timer(c->timer);
    c->timer = NULL;
    c->enabled = c->running = false;
}

esp_err_t acquisition_clock_init(acquisition_clock_t *c)
{
    c->owner = xTaskGetCurrentTaskHandle();
    gptimer_config_t config = {.clk_src = GPTIMER_CLK_SRC_DEFAULT, .direction = GPTIMER_COUNT_UP,
                               .resolution_hz = 1000000, .intr_priority = 2};
    esp_err_t err = gptimer_new_timer(&config, &c->timer);
    const gptimer_event_callbacks_t callbacks = {.on_alarm = alarm_fired};
    if (err == ESP_OK) err = gptimer_register_event_callbacks(c->timer, &callbacks, c);
    if (err == ESP_OK) { err = gptimer_enable(c->timer); c->enabled = err == ESP_OK; }
    if (err == ESP_OK) { err = gptimer_start(c->timer); c->running = err == ESP_OK; }
    uint32_t resolution;
    if (err == ESP_OK) err = gptimer_get_resolution(c->timer, &resolution);
    if (err == ESP_OK && resolution != 1000000) err = ESP_ERR_INVALID_STATE;
    if (err != ESP_OK) acquisition_clock_close(c);
    return err;
}

esp_err_t acquisition_clock_now(acquisition_clock_t *c, uint64_t *now)
{
    return gptimer_get_raw_count(c->timer, now);
}

esp_err_t acquisition_clock_end(acquisition_clock_t *c)
{
    // Same-core ISR cannot remain running concurrently with this task. The
    // callback gates late IRQs and no periodic alarm can queue work during FFT.
    c->armed = false;
    return gptimer_set_alarm_action(c->timer, NULL);
}

esp_err_t acquisition_clock_begin(acquisition_clock_t *c, uint64_t *first,
                                 uint32_t period, acquisition_stats_t *s)
{
    esp_err_t err = acquisition_clock_end(c);
    uint32_t old;
    if (xTaskNotifyWait(0, UINT32_MAX, &old, 0) == pdTRUE) ++s->stale_drained;
    uint64_t now;
    if (err == ESP_OK) err = acquisition_clock_now(c, &now);
    if (err == ESP_OK) *first = now + period;
    return err;
}

acquisition_reason_t acquisition_clock_wait(acquisition_clock_t *c, uint64_t deadline,
                                           uint64_t window_end, uint32_t period,
                                           acquisition_stats_t *s, esp_err_t *error)
{
    *error = ESP_OK;
    uint32_t value;
    if (xTaskNotifyWait(0, UINT32_MAX, &value, 0) == pdTRUE) return ACQ_STALE_NOTIFICATION;
    uint64_t now;
    *error = acquisition_clock_now(c, &now);
    if (*error != ESP_OK) return ACQ_CLOCK_ERROR;
    if (now >= deadline) {
        acquisition_metric_add(&s->arm_late, now - deadline);
        return now >= window_end ? ACQ_WINDOW_TIMEOUT : ACQ_ARM_LATE;
    }
    gptimer_alarm_config_t alarm = {.alarm_count = deadline}; // Never auto-reload.
    c->irq_deadline = 0;
    c->armed = true;
    *error = gptimer_set_alarm_action(c->timer, &alarm);
    if (*error != ESP_OK) { c->armed = false; return ACQ_CLOCK_ERROR; }
    BaseType_t received = xTaskNotifyWait(0, UINT32_MAX, &value, pdMS_TO_TICKS(20));
    *error = acquisition_clock_now(c, &now);
    if (*error != ESP_OK) return ACQ_CLOCK_ERROR;
    if (received != pdTRUE) return now >= window_end ? ACQ_WINDOW_TIMEOUT : ACQ_NOTIFY_TIMEOUT;
    if (value != (uint32_t)deadline || c->irq_deadline != deadline || c->irq_at < deadline || now < c->irq_at) {
        return ACQ_STALE_NOTIFICATION;
    }
    acquisition_metric_add(&s->irq, c->irq_at - deadline);
    acquisition_metric_add(&s->notification, now - c->irq_at);
    acquisition_metric_add(&s->wake, now - deadline);
    return acquisition_check_wake(now, deadline, window_end, period);
}
