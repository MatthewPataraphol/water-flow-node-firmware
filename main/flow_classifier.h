#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "flow_types.h"

typedef struct {
    unsigned sample_hz, fft_samples, band_low_hz, band_high_hz;
    unsigned on_threshold_ug, off_threshold_ug, required_windows;
    bool dual, reference_correction;
    unsigned reference_scale_milli;
} flow_classifier_config_t;

typedef struct flow_classifier flow_classifier_t;
typedef struct {
    float pipe_rms_g, reference_rms_g, detection_rms_g, peak_hz;
    flow_state_t state;
} flow_classifier_result_t;

esp_err_t flow_classifier_validate(const flow_classifier_config_t *config);
esp_err_t flow_classifier_create(const flow_classifier_config_t *config, flow_classifier_t **out);
void flow_classifier_destroy(flow_classifier_t *classifier);
// Invalid/gapped windows break consecutive confirmation, retaining the last state.
void flow_classifier_invalidate(flow_classifier_t *classifier);
// Samples in g, channel-major [X: N floats][Y: N][Z: N]. Both sensors required
// in dual mode even if reference correction is disabled. No allocations per call.
esp_err_t flow_classifier_process(flow_classifier_t *classifier, const float *pipe,
                                  const float *reference, size_t count_per_axis,
                                  flow_classifier_result_t *result);
// Power in g^2, from summed XYZ band power. Also used by numerical tests.
esp_err_t flow_classifier_classify_power(flow_classifier_t *classifier, float pipe_power,
                                        float reference_power, flow_classifier_result_t *result);
