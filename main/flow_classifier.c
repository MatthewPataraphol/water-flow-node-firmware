#include "flow_classifier.h"
#include <math.h>
#include <stdlib.h>
#include "kiss_fft.h"

struct flow_classifier {
    flow_classifier_config_t config;
    kiss_fft_cfg fft;
    kiss_fft_cpx *input, *output;
    float *window;
    float window_power;
    flow_state_t state;
    unsigned consecutive;
};

esp_err_t flow_classifier_validate(const flow_classifier_config_t *c)
{
    if (!c || c->sample_hz < 1000 || c->sample_hz > 2000 ||
        1000000 % c->sample_hz != 0 || c->fft_samples < 128 || c->fft_samples > 1024 ||
        (c->fft_samples & (c->fft_samples - 1)) || c->band_low_hz < 1 ||
        c->band_low_hz >= c->band_high_hz || c->band_high_hz > c->sample_hz / 2 ||
        c->on_threshold_ug <= c->off_threshold_ug || c->on_threshold_ug > 2000000 ||
        !c->off_threshold_ug || c->required_windows < 1 || c->required_windows > 100 ||
        c->reference_scale_milli > 10000 || (c->reference_correction && !c->dual)) {
        return ESP_ERR_INVALID_ARG;
    }
    // At least one FFT bin must fall in the inclusive detection band.
    unsigned first = (c->band_low_hz * c->fft_samples + c->sample_hz - 1) / c->sample_hz;
    unsigned last = c->band_high_hz * c->fft_samples / c->sample_hz;
    return first <= last ? ESP_OK : ESP_ERR_INVALID_ARG;
}

esp_err_t flow_classifier_create(const flow_classifier_config_t *config, flow_classifier_t **out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    *out = NULL;
    esp_err_t err = flow_classifier_validate(config);
    if (err != ESP_OK) return err;
    flow_classifier_t *c = calloc(1, sizeof(*c));
    if (!c) return ESP_ERR_NO_MEM;
    c->config = *config;
    c->state = FLOW_STATE_NO_FLOW; // Same hysteresis starting state as the reference.
    unsigned n = config->fft_samples;
    c->fft = kiss_fft_alloc((int)n, 0, NULL, NULL);
    c->input = calloc(n, sizeof(*c->input));
    c->output = calloc(n, sizeof(*c->output));
    c->window = calloc(n, sizeof(*c->window));
    if (!c->fft || !c->input || !c->output || !c->window) {
        flow_classifier_destroy(c);
        return ESP_ERR_NO_MEM;
    }
    double sum = 0;
    for (unsigned i = 0; i < n; ++i) {
        double w = 0.54 - 0.46 * cos(2.0 * 3.14159265358979323846 * i / (n - 1));
        c->window[i] = (float)w;
        sum += w * w;
    }
    c->window_power = (float)(sum / n);
    *out = c;
    return ESP_OK;
}

void flow_classifier_destroy(flow_classifier_t *c)
{
    if (!c) return;
    kiss_fft_free(c->fft);
    free(c->input);
    free(c->output);
    free(c->window);
    free(c);
}

void flow_classifier_invalidate(flow_classifier_t *c)
{
    if (c) c->consecutive = 0;
}

static esp_err_t total_power(flow_classifier_t *c, const float *xyz, float *power, float *peak_hz)
{
    const unsigned n = c->config.fft_samples;
    float sum_power = 0, peak_squared = 0;
    *peak_hz = 0;
    for (unsigned axis = 0; axis < 3; ++axis) {
        const float *samples = xyz + axis * n;
        double mean = 0;
        for (unsigned i = 0; i < n; ++i) {
            if (!isfinite(samples[i]) || fabsf(samples[i]) > 2.0f) return ESP_ERR_INVALID_ARG;
            mean += samples[i];
        }
        mean /= n;
        for (unsigned i = 0; i < n; ++i) {
            c->input[i].r = (samples[i] - (float)mean) * c->window[i];
            c->input[i].i = 0;
        }
        kiss_fft(c->fft, c->input, c->output);
        for (unsigned k = 1; k <= n / 2; ++k) {
            float hz = (float)k * c->config.sample_hz / n;
            if (hz < c->config.band_low_hz || hz > c->config.band_high_hz) continue;
            float re = c->output[k].r, im = c->output[k].i;
            float magnitude_squared = re * re + im * im;
            if (magnitude_squared > peak_squared) {
                peak_squared = magnitude_squared;
                *peak_hz = hz; // Strongest bin across axes, as in the Arduino code.
            }
            sum_power += magnitude_squared * (k == n / 2 ? 1.0f : 2.0f);
        }
    }
    *power = sum_power / ((float)n * n * c->window_power);
    return isfinite(*power) ? ESP_OK : ESP_ERR_INVALID_ARG;
}

esp_err_t flow_classifier_classify_power(flow_classifier_t *c, float pipe_power,
                                        float reference_power, flow_classifier_result_t *out)
{
    if (out) *out = (flow_classifier_result_t){.state = FLOW_STATE_UNKNOWN};
    if (!c || !out || !isfinite(pipe_power) || pipe_power < 0 ||
        (c->config.dual && (!isfinite(reference_power) || reference_power < 0))) {
        flow_classifier_invalidate(c);
        return ESP_ERR_INVALID_ARG;
    }
    float detection_power = pipe_power;
    if (c->config.reference_correction) {
        detection_power = fmaxf(0, pipe_power - c->config.reference_scale_milli * 0.001f * reference_power);
    }
    out->pipe_rms_g = sqrtf(pipe_power);
    out->reference_rms_g = c->config.dual ? sqrtf(reference_power) : 0;
    out->detection_rms_g = sqrtf(detection_power);
    bool qualifies = c->state == FLOW_STATE_NO_FLOW
                     ? out->detection_rms_g > c->config.on_threshold_ug * 0.000001f
                     : out->detection_rms_g < c->config.off_threshold_ug * 0.000001f;
    c->consecutive = qualifies ? c->consecutive + 1 : 0;
    if (c->consecutive >= c->config.required_windows) {
        c->state = c->state == FLOW_STATE_NO_FLOW ? FLOW_STATE_FLOW : FLOW_STATE_NO_FLOW;
        c->consecutive = 0;
    }
    out->state = c->state;
    return ESP_OK;
}

esp_err_t flow_classifier_process(flow_classifier_t *c, const float *pipe, const float *reference,
                                  size_t count, flow_classifier_result_t *out)
{
    if (out) *out = (flow_classifier_result_t){.state = FLOW_STATE_UNKNOWN};
    if (!c || !pipe || !out || count != c->config.fft_samples || (c->config.dual && !reference)) {
        flow_classifier_invalidate(c);
        return ESP_ERR_INVALID_ARG;
    }
    float pipe_power, reference_power = 0, peak_hz, reference_peak;
    esp_err_t err = total_power(c, pipe, &pipe_power, &peak_hz);
    if (err == ESP_OK && c->config.dual) {
        err = total_power(c, reference, &reference_power, &reference_peak);
    }
    if (err != ESP_OK) {
        flow_classifier_invalidate(c);
        return err;
    }
    err = flow_classifier_classify_power(c, pipe_power, reference_power, out);
    if (err == ESP_OK) out->peak_hz = peak_hz;
    return err;
}
