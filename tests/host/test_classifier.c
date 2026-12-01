#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "flow_classifier.h"

static const double PI = 3.14159265358979323846;
static flow_classifier_config_t defaults(void)
{
    return (flow_classifier_config_t){.sample_hz=2000, .fft_samples=256,
        .band_low_hz=150, .band_high_hz=1000, .on_threshold_ug=10000,
        .off_threshold_ug=7000, .required_windows=3, .reference_scale_milli=1000};
}
static flow_classifier_t *create(flow_classifier_config_t cfg)
{
    flow_classifier_t *c = NULL;
    assert(flow_classifier_create(&cfg, &c) == ESP_OK && c);
    return c;
}
static void near(double actual, double expected)
{
    assert(fabs(actual - expected) <= 2e-10 + fabs(expected) * 2e-5);
}
static void tone(float *xyz, unsigned n, unsigned axis, double bin, double amplitude, double dc)
{
    for (unsigned i=0; i<n; ++i) xyz[axis*n+i] = (float)(dc + amplitude*sin(2*PI*bin*i/n));
}
// Independent double-precision DFT of the reference algorithm: remove DC,
// symmetric Hamming (no amplitude compensation), sum positive bins including
// Nyquist only once, divide by N^2*mean(w^2), then add XYZ powers.
static double reference_power(const float *xyz, flow_classifier_config_t cfg)
{
    unsigned n = cfg.fft_samples;
    double window_power = 0, power = 0;
    for (unsigned i=0; i<n; ++i) {
        double w = .54-.46*cos(2*PI*i/(n-1));
        window_power += w*w/n;
    }
    for (unsigned a=0; a<3; ++a) {
        double mean=0;
        for (unsigned i=0; i<n; ++i) mean += xyz[a*n+i]/(double)n;
        for (unsigned k=1; k<=n/2; ++k) {
            double hz = (double)k*cfg.sample_hz/n;
            if (hz < cfg.band_low_hz || hz > cfg.band_high_hz) continue;
            double re=0, im=0;
            for (unsigned i=0; i<n; ++i) {
                double v=(xyz[a*n+i]-mean)*(.54-.46*cos(2*PI*i/(n-1)));
                re += v*cos(2*PI*k*i/n);
                im -= v*sin(2*PI*k*i/n);
            }
            power += (re*re+im*im)*(k==n/2 ? 1 : 2);
        }
    }
    return power/(n*(double)n*window_power);
}
static void invalid_config(void)
{
    flow_classifier_config_t cfg = defaults(), bad;
    assert(flow_classifier_validate(NULL) == ESP_ERR_INVALID_ARG);
#define BAD(field, value) do { bad=cfg; bad.field=(value); assert(flow_classifier_validate(&bad)==ESP_ERR_INVALID_ARG); } while(0)
    BAD(sample_hz, 0); BAD(sample_hz, 999); BAD(sample_hz, 1999); BAD(sample_hz, 2001);
    BAD(fft_samples, 0); BAD(fft_samples, 127); BAD(fft_samples, 255); BAD(fft_samples, 2048);
    BAD(band_low_hz, 0); BAD(band_low_hz, 1000); BAD(band_high_hz, 1001);
    BAD(on_threshold_ug, 7000); BAD(off_threshold_ug, 10001); BAD(off_threshold_ug, 0);
    BAD(on_threshold_ug, 2000001); BAD(required_windows, 0); BAD(required_windows, 101);
    BAD(reference_scale_milli, 10001); BAD(reference_correction, true);
#undef BAD
    bad=cfg; bad.band_low_hz=151; bad.band_high_hz=152;
    assert(flow_classifier_validate(&bad)==ESP_ERR_INVALID_ARG); // No FFT bins.
    flow_classifier_t *c=(void *)1;
    assert(flow_classifier_create(&bad, &c)==ESP_ERR_INVALID_ARG && !c);
    assert(flow_classifier_create(&cfg, NULL)==ESP_ERR_INVALID_ARG);
    puts("PASS: invalid classifier configuration, FFT lengths, rates, thresholds and band relationships");
}
static void fft_tests(void)
{
    flow_classifier_config_t cfg=defaults();
    for (unsigned n=128; n<=1024; n*=2) {
        cfg.fft_samples=n;
        float *xyz=calloc(3*n,sizeof(float)); assert(xyz);
        tone(xyz,n,0,n/8,.020,1.0);
        tone(xyz,n,1,n/4,.030,-.25);
        tone(xyz,n,2,n/16,.01,0); // Below band; some leakage is expected.
        flow_classifier_t *c=create(cfg);
        flow_classifier_result_t result;
        assert(flow_classifier_process(c,xyz,NULL,n,&result)==ESP_OK);
        near(result.pipe_rms_g*result.pipe_rms_g,reference_power(xyz,cfg));
        near(result.pipe_rms_g*result.pipe_rms_g,.020*.020/2+.030*.030/2);
        assert(result.peak_hz==500);
        flow_classifier_destroy(c); free(xyz);
    }
    puts("PASS: all four FFT lengths match independent double DFT; DC/Hamming normalization and XYZ sum");
    cfg=defaults();
    float xyz[3*256]={0};
    flow_classifier_result_t result;
    flow_classifier_t *c=create(cfg);
    tone(xyz,256,0,40,.020,0);
    assert(flow_classifier_process(c,xyz,NULL,256,&result)==ESP_OK);
    near(result.pipe_rms_g,.020/sqrt(2));
    assert(result.peak_hz==312.5f);
    tone(xyz,256,0,10,.020,0);
    assert(flow_classifier_process(c,xyz,NULL,256,&result)==ESP_OK && result.pipe_rms_g<.00001f);
    flow_classifier_destroy(c);
    cfg.band_high_hz=500; c=create(cfg);
    tone(xyz,256,0,100,.020,0);
    assert(flow_classifier_process(c,xyz,NULL,256,&result)==ESP_OK && result.pipe_rms_g<.00001f);
    flow_classifier_destroy(c);
    puts("PASS: frequencies inside, below and above detection band; strongest-bin frequency");
    cfg=defaults(); c=create(cfg); memset(xyz,0,sizeof(xyz));
    for(unsigned i=0;i<256;++i) xyz[i]=(i&1) ? -.02f : .02f;
    assert(flow_classifier_process(c,xyz,NULL,256,&result)==ESP_OK);
    near(result.pipe_rms_g,.020); // Nyquist must NOT be doubled.
    near(result.pipe_rms_g*result.pipe_rms_g,reference_power(xyz,cfg));
    flow_classifier_destroy(c);
    puts("PASS: Nyquist energy counted once, including adjacent Hamming leakage");
    c=create(cfg); memset(xyz,0,sizeof(xyz));
    tone(xyz,256,0,37.35,.013,.8);
    tone(xyz,256,1,79.125,.007,-.4);
    tone(xyz,256,2,12.7,.02,.2);
    assert(flow_classifier_process(c,xyz,NULL,256,&result)==ESP_OK);
    near(result.pipe_rms_g*result.pipe_rms_g,reference_power(xyz,cfg));
    flow_classifier_destroy(c);
    puts("PASS: non-bin-centered signals and spectral leakage match reference DFT on identical samples");
}
static void reference_tests(void)
{
    flow_classifier_config_t cfg=defaults(); cfg.dual=true; cfg.reference_correction=true;
    flow_classifier_t *c=create(cfg);
    float pipe[768]={0}, ref[768]={0};
    tone(pipe,256,0,40,.030,0); tone(ref,256,0,40,.020,0);
    flow_classifier_result_t r;
    assert(flow_classifier_process(c,pipe,ref,256,&r)==ESP_OK);
    near(r.detection_rms_g,sqrt((.030*.030-.020*.020)/2));
    tone(ref,256,0,40,.040,0);
    assert(flow_classifier_process(c,pipe,ref,256,&r)==ESP_OK && r.detection_rms_g==0);
    flow_classifier_destroy(c);
    cfg.reference_scale_milli=500; c=create(cfg);
    assert(flow_classifier_process(c,pipe,ref,256,&r)==ESP_OK);
    near(r.detection_rms_g,sqrt((.030*.030-.5*.040*.040)/2));
    flow_classifier_destroy(c);
    cfg.reference_correction=false; c=create(cfg);
    assert(flow_classifier_process(c,pipe,ref,256,&r)==ESP_OK);
    near(r.detection_rms_g,.030/sqrt(2));
    assert(flow_classifier_process(c,pipe,NULL,256,&r)==ESP_ERR_INVALID_ARG && r.state==FLOW_STATE_UNKNOWN);
    flow_classifier_destroy(c);
    puts("PASS: reference power subtraction, fixed-point scale, negative clamp and correction disabled");
}
static void hysteresis_and_invalid(void)
{
    flow_classifier_config_t cfg=defaults(); flow_classifier_t *c=create(cfg);
    flow_classifier_result_t r;
#define POWER(v) assert(flow_classifier_classify_power(c,(v)*(v),0,&r)==ESP_OK)
    POWER(.02f); assert(r.state==FLOW_STATE_NO_FLOW);
    POWER(.02f); assert(r.state==FLOW_STATE_NO_FLOW);
    POWER(.008f); assert(r.state==FLOW_STATE_NO_FLOW); // Interrupted count.
    POWER(.02f); POWER(.02f); POWER(.02f); assert(r.state==FLOW_STATE_FLOW);
    POWER(.008f); assert(r.state==FLOW_STATE_FLOW); // Hysteresis band holds state.
    POWER(.001f); POWER(.001f); POWER(.008f); assert(r.state==FLOW_STATE_FLOW);
    POWER(.001f); POWER(.001f); POWER(.001f); assert(r.state==FLOW_STATE_NO_FLOW);
    // Exact boundary: match the firmware's conversion to avoid decimal rounding ambiguity.
    float on=cfg.on_threshold_ug*.000001f, off=cfg.off_threshold_ug*.000001f;
    POWER(on); POWER(on); POWER(on); assert(r.state==FLOW_STATE_NO_FLOW);
    POWER(.02f); POWER(.02f); POWER(.02f); assert(r.state==FLOW_STATE_FLOW);
    POWER(off); POWER(off); POWER(off); assert(r.state==FLOW_STATE_FLOW);
    puts("PASS: strict hysteresis boundaries and three consecutive qualifying windows");
    POWER(.001f); POWER(.001f);
    assert(flow_classifier_classify_power(c,NAN,0,&r)==ESP_ERR_INVALID_ARG && r.state==FLOW_STATE_UNKNOWN);
    POWER(.001f); assert(r.state==FLOW_STATE_FLOW); // Fault breaks confirmation.
    float xyz[768]={0}; xyz[0]=INFINITY;
    assert(flow_classifier_process(c,xyz,NULL,256,&r)==ESP_ERR_INVALID_ARG && r.state==FLOW_STATE_UNKNOWN);
    xyz[0]=2.1f;
    assert(flow_classifier_process(c,xyz,NULL,256,&r)==ESP_ERR_INVALID_ARG);
    assert(flow_classifier_process(c,NULL,NULL,256,&r)==ESP_ERR_INVALID_ARG);
    assert(flow_classifier_process(c,xyz,NULL,255,&r)==ESP_ERR_INVALID_ARG);
    assert(flow_classifier_classify_power(c,-1,0,&r)==ESP_ERR_INVALID_ARG);
    assert(flow_classifier_classify_power(c,0,0,NULL)==ESP_ERR_INVALID_ARG);
    flow_classifier_destroy(c);
    cfg.dual=true; c=create(cfg);
    assert(flow_classifier_classify_power(c,0,NAN,&r)==ESP_ERR_INVALID_ARG && r.state==FLOW_STATE_UNKNOWN);
    flow_classifier_destroy(c);
    puts("PASS: invalid/missing/nonfinite/clipped data produce UNKNOWN and reset confirmation");
#undef POWER
}
int main(void)
{
    invalid_config(); fft_tests(); reference_tests(); hysteresis_and_invalid();
    puts("All 8 classifier groups passed.");
    return 0;
}
