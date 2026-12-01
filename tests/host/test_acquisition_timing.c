#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "acquisition_timing.h"

int main(void)
{
    assert(acquisition_check_wake(500,500,128500,500)==ACQ_OK);
    assert(acquisition_check_wake(625,500,128500,500)==ACQ_OK);
    assert(acquisition_check_wake(626,500,128500,500)==ACQ_WAKE_LATE);
    assert(acquisition_check_wake(499,500,128500,500)==ACQ_STALE_NOTIFICATION);
    assert(acquisition_check_wake(1000,500,128500,500)==ACQ_MISSED_SAMPLE);
    assert(acquisition_check_wake(128499,128000,128500,500)==ACQ_WAKE_LATE);
    assert(acquisition_check_wake(128500,128000,128500,500)==ACQ_WINDOW_TIMEOUT);
    puts("PASS: absolute deadlines, exact tolerance/last-window boundaries and missed-sample rejection");

    acquisition_window_t w={0}; acquisition_metric_t m={0};
    assert(acquisition_check_read(&w,0,0,540,500,&m)==ACQ_OK);
    assert(acquisition_check_read(&w,0,1,1165,500,&m)==ACQ_OK);
    assert(acquisition_check_read(&w,0,2,1666,500,&m)==ACQ_SAMPLE_JITTER); // Phase drift 126us.
    assert(m.count==2 && m.max_us==125 && m.sum_us==126);
    w=(acquisition_window_t){0}; m=(acquisition_metric_t){0};
    assert(acquisition_check_read(&w,1,0,580,500,&m)==ACQ_OK);
    assert(acquisition_check_read(&w,1,1,1080,500,&m)==ACQ_OK);
    assert(acquisition_check_read(&w,1,2,1706,500,&m)==ACQ_SAMPLE_JITTER);
    puts("PASS: independent sensor completion intervals and phase drift retain the 125us quality limit");

    acquisition_stats_t s={0}; w=(acquisition_window_t){0};
    acquisition_complete_pair(&w,580); acquisition_complete_pair(&w,1080); acquisition_complete_pair(&w,1580);
    acquisition_finish(&s,&w,ACQ_OK,1600);
    assert(s.attempts==1 && s.valid==1 && s.invalid==0 && s.last_samples==3 && fabsf(s.effective_hz-2000)<.01f);
    acquisition_finish(&s,&w,ACQ_SPI_ERROR,1700);
    assert(s.attempts==2 && s.valid==1 && s.invalid==1 && s.failures[ACQ_SPI_ERROR]==1);
    assert(!acquisition_reason_is_overrun(ACQ_SPI_ERROR) && acquisition_reason_is_overrun(ACQ_NOTIFY_TIMEOUT));
    acquisition_metric_add(&m,1000); assert(m.max_us==1000 && m.count==3);
    puts("PASS: valid/invalid/attempt and reason counters, averages, maxima and effective sampling frequency");
    for(unsigned r=0;r<ACQ_REASON_COUNT;++r) assert(strcmp(acquisition_reason_name((acquisition_reason_t)r),"unknown"));
    assert(!strcmp(acquisition_reason_name((acquisition_reason_t)-1),"unknown"));
    puts("PASS: every failure category is named and SPI faults remain distinct from timing faults");
    return 0;
}
