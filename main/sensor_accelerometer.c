#include "sensor_accelerometer.h"
#include "sdkconfig.h"

#if CONFIG_FLOW_SENSOR_ACCELEROMETER
#include <inttypes.h>
#include <stdlib.h>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "flow_classifier.h"
#include "flow_state.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "iis3dwb.h"
#include "acquisition_clock.h"

static const char *TAG = "sensor_accel";
typedef struct {
    flow_classifier_config_t config;
    iis3dwb_pins_t pins;
    flow_classifier_t *classifier;
    float *samples;
    iis3dwb_bus_t bus;
    acquisition_clock_t clock;
    acquisition_stats_t stats;
    acquisition_window_t window;
    unsigned overruns, sensor_errors, init_errors, clock_errors;
} accelerometer_t;

static esp_err_t check_sensors(accelerometer_t *c)
{
    esp_err_t err = iis3dwb_check(c->bus.pipe);
    if (err == ESP_OK && c->config.dual) err = iis3dwb_check(c->bus.reference);
    return err;
}

static acquisition_reason_t sensor_error_reason(esp_err_t err)
{
    if (err == ESP_ERR_NOT_FINISHED) return ACQ_DATA_MISSING;
    if (err == ESP_ERR_INVALID_RESPONSE || err == ESP_ERR_INVALID_SIZE) return ACQ_DATA_INVALID;
    return ACQ_SPI_ERROR; // Includes an actual SPI API ESP_ERR_TIMEOUT.
}

static acquisition_reason_t acquire(accelerometer_t *c, int64_t *observed_ms, esp_err_t *api_error)
{
    const unsigned n = c->config.fft_samples;
    const uint32_t period = 1000000 / c->config.sample_hz;
    acquisition_reason_t reason = ACQ_OK;
    c->window = (acquisition_window_t){0};
    *api_error = check_sensors(c);
    float xyz[3];
    // Discard pre-window output so BDU does not retain an old sample.
    if (*api_error == ESP_OK) *api_error = iis3dwb_read(c->bus.pipe, xyz);
    if (*api_error == ESP_OK && c->config.dual) *api_error = iis3dwb_read(c->bus.reference, xyz);
    if (*api_error != ESP_OK) return sensor_error_reason(*api_error);
    uint64_t first;
    *api_error = acquisition_clock_begin(&c->clock, &first, period, &c->stats);
    if (*api_error != ESP_OK) return ACQ_CLOCK_ERROR;
    const uint64_t window_end = first + (uint64_t)n * period;
    for (unsigned i = 0; i < n; ++i) {
        const uint64_t deadline = first + (uint64_t)i * period;
        reason = acquisition_clock_wait(&c->clock, deadline, window_end, period, &c->stats, api_error);
        if (reason != ACQ_OK) break;
        int64_t pair_started = esp_timer_get_time();
        for (unsigned sensor = 0; sensor < (c->config.dual ? 2U : 1U); ++sensor) {
            *api_error = iis3dwb_read(sensor ? c->bus.reference : c->bus.pipe, xyz);
            if (*api_error != ESP_OK) { reason = sensor_error_reason(*api_error); break; }
            uint64_t read_at;
            *api_error = acquisition_clock_now(&c->clock, &read_at);
            if (*api_error != ESP_OK) { reason = ACQ_CLOCK_ERROR; break; }
            reason = acquisition_check_read(&c->window, sensor, i, read_at, period, &c->stats.interval_error);
            if (reason != ACQ_OK) break;
            for (unsigned a = 0; a < 3; ++a) c->samples[(3 * sensor + a) * n + i] = xyz[a];
        }
        int64_t finished = esp_timer_get_time();
        acquisition_metric_add(&c->stats.pair, (uint64_t)(finished - pair_started));
        if (reason != ACQ_OK) break;
        uint64_t hardware_now;
        *api_error = acquisition_clock_now(&c->clock, &hardware_now);
        if (*api_error != ESP_OK) { reason = ACQ_CLOCK_ERROR; break; }
        if (hardware_now >= deadline + period) { reason = ACQ_READ_DEADLINE; break; }
        acquisition_complete_pair(&c->window, hardware_now);
        *observed_ms = finished / 1000; // Last XYZ read's monotonic observation time.
    }
    esp_err_t end_error = acquisition_clock_end(&c->clock);
    if (reason == ACQ_OK && end_error != ESP_OK) { *api_error = end_error; reason = ACQ_CLOCK_ERROR; }
    if (reason == ACQ_OK) {
        *api_error = check_sensors(c);
        if (*api_error != ESP_OK) reason = sensor_error_reason(*api_error);
    }
    return reason;
}

#if CONFIG_FLOW_ACCEL_DIAGNOSTICS
static double average(const acquisition_metric_t *m)
{
    return m->count ? (double)m->sum_us / m->count : 0;
}
#endif

static void diagnostics(accelerometer_t *c, const flow_classifier_result_t *result,
                        int64_t *next_log)
{
#if CONFIG_FLOW_ACCEL_DIAGNOSTICS
    int64_t now = esp_timer_get_time();
    if (now < *next_log) return;
    *next_log = now + (int64_t)CONFIG_FLOW_ACCEL_DIAGNOSTIC_INTERVAL_S * 1000000;
    const acquisition_stats_t *s = &c->stats;
    ESP_LOGI(TAG, "windows attempts=%" PRIu64 " valid=%" PRIu64 " invalid=%" PRIu64
             " valid_pct=%.2f samples=%u/%u reason=%s stale_drained=%" PRIu64,
             s->attempts, s->valid, s->invalid, s->attempts ? 100.0 * s->valid / s->attempts : 0,
             s->last_samples, c->config.fft_samples, acquisition_reason_name(s->last_reason), s->stale_drained);
    ESP_LOGI(TAG, "failures clock=%" PRIu64 " notify_timeout=%" PRIu64 " stale=%" PRIu64
             " wake_late=%" PRIu64 " arm_late=%" PRIu64 " missed=%" PRIu64 " read_deadline=%" PRIu64
             " jitter=%" PRIu64 " window_timeout=%" PRIu64,
             s->failures[ACQ_CLOCK_ERROR], s->failures[ACQ_NOTIFY_TIMEOUT], s->failures[ACQ_STALE_NOTIFICATION],
             s->failures[ACQ_WAKE_LATE], s->failures[ACQ_ARM_LATE], s->failures[ACQ_MISSED_SAMPLE], s->failures[ACQ_READ_DEADLINE],
             s->failures[ACQ_SAMPLE_JITTER], s->failures[ACQ_WINDOW_TIMEOUT]);
    ESP_LOGI(TAG, "failures spi=%" PRIu64 " missing=%" PRIu64 " data=%" PRIu64
             " classifier=%" PRIu64 " init_errors=%u clock_errors=%u sensor_errors=%u overruns=%u",
             s->failures[ACQ_SPI_ERROR], s->failures[ACQ_DATA_MISSING], s->failures[ACQ_DATA_INVALID],
             s->failures[ACQ_CLASSIFIER_ERROR], c->init_errors, c->clock_errors, c->sensor_errors, c->overruns);
    acquisition_metric_t spi = iis3dwb_transaction_timing();
    ESP_LOGI(TAG, "us avg/max wake=%.1f/%" PRIu32 " irq=%.1f/%" PRIu32 " notify=%.1f/%" PRIu32
             " arm_late=%.1f/%" PRIu32 " spi=%.1f/%" PRIu32 " pair=%.1f/%" PRIu32 " interval_error=%.1f/%" PRIu32,
             average(&s->wake), s->wake.max_us, average(&s->irq), s->irq.max_us,
             average(&s->notification), s->notification.max_us, average(&s->arm_late), s->arm_late.max_us,
             average(&spi), spi.max_us,
             average(&s->pair), s->pair.max_us, average(&s->interval_error), s->interval_error.max_us);
    ESP_LOGI(TAG, "acquire=%" PRIu32 "us FFT_avg/max=%.1f/%" PRIu32
             "us effective_hz=%.2f core=%d priority=%u stack_free=%uB heap_free=%" PRIu32 "B",
             s->last_acquisition_us, average(&s->fft), s->fft.max_us, (double)s->effective_hz,
             xPortGetCoreID(), (unsigned)uxTaskPriorityGet(NULL),
             (unsigned)uxTaskGetStackHighWaterMark(NULL), esp_get_free_heap_size());
    if (result) {
        if (c->config.dual) {
            ESP_LOGI(TAG, "Pipe RMS=%.6f g Ref RMS=%.6f g Detection RMS=%.6f g Peak=%.2f Hz %s",
                     (double)result->pipe_rms_g, (double)result->reference_rms_g,
                     (double)result->detection_rms_g, (double)result->peak_hz, flow_state_name(result->state));
        } else {
            ESP_LOGI(TAG, "Pipe RMS=%.6f g Detection RMS=%.6f g Peak=%.2f Hz %s",
                     (double)result->pipe_rms_g, (double)result->detection_rms_g,
                     (double)result->peak_hz, flow_state_name(result->state));
        }
    } else {
        ESP_LOGI(TAG, "No valid classification for this attempt");
    }
#else
    (void)c; (void)result; (void)next_log;
#endif
}

static void accelerometer_task(void *arg)
{
    accelerometer_t *c = arg;
#if CONFIG_FLOW_ACCEL_TIMING_DIAGNOSTICS
    iis3dwb_set_timing_enabled(true);
#else
    iis3dwb_set_timing_enabled(false);
#endif
    int64_t next_diagnostic = 0, next_error_log = 0;
    unsigned bad_windows = 0;
    ESP_LOGI(TAG, "Acquisition: CPU%d priority=%u GPTimer 1MHz one-shot IRQ2, polling SPI; CPU frequency unchanged",
             xPortGetCoreID(), (unsigned)uxTaskPriorityGet(NULL));
    for (;;) {
        // Register the timer ISR HERE, on the acquisition core, not app_main's core.
        if (!c->clock.timer) {
            esp_err_t err = acquisition_clock_init(&c->clock);
            if (err != ESP_OK) {
                ++c->clock_errors;
                ESP_LOGE(TAG, "GPTimer initialization failed (%s); retry in 5s", esp_err_to_name(err));
                vTaskDelay(pdMS_TO_TICKS(5000));
                continue;
            }
        }
        if (!c->bus.initialized) {
            esp_err_t err = iis3dwb_open(&c->bus, &c->pins, CONFIG_FLOW_SPI_CLOCK_HZ);
            if (err != ESP_OK) {
                ++c->init_errors; ++c->sensor_errors;
                ESP_LOGE(TAG, "IIS3DWB initialization failed (%s); sensing unavailable, retry in 5s",
                         esp_err_to_name(err));
                vTaskDelay(pdMS_TO_TICKS(5000));
                continue;
            }
            bad_windows = 0;
            flow_classifier_invalidate(c->classifier);
            ESP_LOGI(TAG, "IIS3DWB ready: %s, +/-2g, CTRL1=0xa2 CTRL3=0x44 CTRL8=0x40",
                     c->config.dual ? "dual (both sensors required)" : "single");
        }
        int64_t observed_ms = 0, started = esp_timer_get_time();
        esp_err_t api_error;
        acquisition_reason_t reason = acquire(c, &observed_ms, &api_error);
        uint32_t acquisition_us = (uint32_t)(esp_timer_get_time() - started);
        flow_classifier_result_t result;
        if (reason == ACQ_OK) {
            int64_t began = esp_timer_get_time();
            esp_err_t err = flow_classifier_process(c->classifier, c->samples,
                c->config.dual ? c->samples + 3 * c->config.fft_samples : NULL,
                c->config.fft_samples, &result);
            acquisition_metric_add(&c->stats.fft, (uint64_t)(esp_timer_get_time() - began));
            if (err != ESP_OK) { api_error = err; reason = ACQ_CLASSIFIER_ERROR; }
        }
        acquisition_finish(&c->stats, &c->window, reason, acquisition_us);
        if (reason != ACQ_OK) {
            if (acquisition_reason_is_overrun(reason)) ++c->overruns;
            else if (reason == ACQ_CLOCK_ERROR) ++c->clock_errors;
            else ++c->sensor_errors;
        }
        diagnostics(c, reason == ACQ_OK ? &result : NULL, &next_diagnostic);
        if (reason != ACQ_OK) {
            bool overrun = acquisition_reason_is_overrun(reason);
            flow_classifier_invalidate(c->classifier);
            int64_t now = esp_timer_get_time();
            if (now >= next_error_log) {
                ESP_LOGW(TAG, "Window rejected: reason=%s samples=%u/%u api=%s; attempts=%" PRIu64 " valid=%" PRIu64,
                         acquisition_reason_name(reason), c->window.samples, c->config.fft_samples,
                         esp_err_to_name(api_error), c->stats.attempts, c->stats.valid);
                next_error_log = now + 5000000;
            }
            if (overrun) bad_windows = 0;
            if (reason == ACQ_CLOCK_ERROR) {
                acquisition_clock_close(&c->clock);
                vTaskDelay(pdMS_TO_TICKS(1000));
            } else if (!overrun && ++bad_windows >= 3) {
                iis3dwb_close(&c->bus);
                vTaskDelay(pdMS_TO_TICKS(5000));
            } else {
                vTaskDelay(pdMS_TO_TICKS(20));
            }
            continue;
        }
        bad_windows = 0;
        unsigned retries = 0;
        // Alarm is disarmed. Keep this state/time through backpressure; never
        // collect a later observation while this one is waiting for acceptance.
        while (flow_state_report_at(result.state, observed_ms) != ESP_OK) {
            if (retries++ % 30 == 0) {
                ESP_LOGW(TAG, "State queue busy; retaining %s at monotonic ms=%" PRId64,
                         flow_state_name(result.state), observed_ms);
            }
            diagnostics(c, &result, &next_diagnostic);
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
        if (retries) flow_classifier_invalidate(c->classifier);
        vTaskDelay(1); // Give lower priorities/idle watchdog a full tick between windows.
    }
}
#endif

esp_err_t sensor_accelerometer_start(void)
{
#if CONFIG_FLOW_SENSOR_ACCELEROMETER
    flow_classifier_config_t config = {
        .sample_hz = CONFIG_FLOW_ACCEL_SAMPLE_HZ, .fft_samples = CONFIG_FLOW_ACCEL_FFT_SAMPLES,
        .band_low_hz = CONFIG_FLOW_ACCEL_BAND_LOW_HZ, .band_high_hz = CONFIG_FLOW_ACCEL_BAND_HIGH_HZ,
        .on_threshold_ug = CONFIG_FLOW_ACCEL_ON_THRESHOLD_UG, .off_threshold_ug = CONFIG_FLOW_ACCEL_OFF_THRESHOLD_UG,
        .required_windows = CONFIG_FLOW_ACCEL_REQUIRED_WINDOWS,
#if CONFIG_FLOW_ACCEL_DUAL
        .dual = true,
#if CONFIG_FLOW_ACCEL_REFERENCE_CORRECTION
        .reference_correction = true,
#endif
        .reference_scale_milli = CONFIG_FLOW_ACCEL_REFERENCE_SCALE_MILLI,
#endif
    };
    iis3dwb_pins_t pins = {.sck = CONFIG_FLOW_SPI_SCK_GPIO, .mosi = CONFIG_FLOW_SPI_MOSI_GPIO,
        .miso = CONFIG_FLOW_SPI_MISO_GPIO, .pipe_cs = CONFIG_FLOW_SPI_PIPE_CS_GPIO,
        .reference_cs = -1, .dual = config.dual};
#if CONFIG_FLOW_ACCEL_DUAL
    pins.reference_cs = CONFIG_FLOW_SPI_REFERENCE_CS_GPIO;
#endif
    if (flow_classifier_validate(&config) != ESP_OK || iis3dwb_validate_pins(&pins) != ESP_OK) {
        ESP_LOGE(TAG, "Invalid SPI/classifier configuration: check pins, FFT power-of-two, "
                 "ON>OFF, band<=Nyquist, and 1000-2000Hz with integer-us period");
        return ESP_ERR_INVALID_ARG;
    }
    ESP_LOGI(TAG, "Sensor mode: SPI IIS3DWB %s; SCK=%d MO=%d MI=%d CS=%d/%d clock=%dHz mode0",
             config.dual ? "dual" : "single", pins.sck, pins.mosi, pins.miso,
             pins.pipe_cs, pins.reference_cs, CONFIG_FLOW_SPI_CLOCK_HZ);
    ESP_LOGI(TAG, "%uHz N=%u band=%u-%uHz ON=%uug OFF=%uug confirm=%u ref=%s scale=%u/1000",
             config.sample_hz, config.fft_samples, config.band_low_hz, config.band_high_hz,
             config.on_threshold_ug, config.off_threshold_ug, config.required_windows,
             config.reference_correction ? "enabled" : "disabled", config.reference_scale_milli);
    ESP_LOGW(TAG, "Experimental thresholds; LPF2=ODR/20 (~1333Hz) exceeds host Nyquist (%uHz). "
             "Aliasing remains; validate mounting/filtering/calibration on hardware", config.sample_hz / 2);
    // Timer ISR context must remain accessible during flash/cache stalls.
    accelerometer_t *c = heap_caps_calloc(1, sizeof(*c), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!c) return ESP_ERR_NO_MEM;
    c->config = config;
    c->pins = pins;
    esp_err_t err = flow_classifier_create(&config, &c->classifier);
    c->samples = calloc((config.dual ? 6 : 3) * config.fft_samples, sizeof(float));
    if (err == ESP_OK && !c->samples) err = ESP_ERR_NO_MEM;
#if CONFIG_FREERTOS_UNICORE
    const BaseType_t core = 0;
#else
    const BaseType_t core = 1;
#endif
    if (err == ESP_OK && xTaskCreatePinnedToCore(accelerometer_task, "sensor_accel", 6144,
                                               c, CONFIG_FLOW_ACCEL_TASK_PRIORITY, NULL, core) != pdPASS) err = ESP_ERR_NO_MEM;
    if (err != ESP_OK) {
        flow_classifier_destroy(c->classifier);
        free(c->samples);
        free(c);
    }
    return err;
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
}
