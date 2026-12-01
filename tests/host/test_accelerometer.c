// Run the real task, GPTimer scheduling layer, timing checks and classifier.
// Hardware and scheduling are deterministic fakes; no physical timing is claimed.
#include <assert.h>
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sensor_accelerometer.h"
#include "acquisition_clock.h"
#include "iis3dwb.h"
#include "flow_state.h"
#include "esp_timer.h"
#include "freertos/task.h"

struct host_gptimer {
    gptimer_event_callbacks_t callbacks;
    void *arg;
    bool enabled, running, alarm_enabled;
    uint64_t alarm_count;
    int64_t started_us;
};
enum scenario { NORMAL, RECOVERY, CLOCK_INIT_FAIL, MISSING, CHECK_FAIL, DUPLICATE_IRQ,
    JITTER, MISSED, NO_IRQ, WINDOW_TIMEOUT, SLOW_READ, COMPLETION_JITTER, SPI_TIMEOUT,
    STALE_TOKEN, STALE_BETWEEN, FFT_GAP, START_DELAY, FAST_IRQ, BACKPRESSURE };
static enum scenario scenario;
static void (*task_fn)(void *);
static void *task_arg;
static gptimer_handle_t timer;
static jmp_buf finished;
static int64_t now_us;
static unsigned windows, index_in_window, opens, closes, reports, attempts, reads, blocked_reads, new_timers;
static unsigned notifications_sent;
static uint32_t forced_isr_delay;
static uint32_t notification_value;
static int64_t blocked_timestamp;
static bool blocked, pending, in_window, in_task, in_isr;

int64_t esp_timer_get_time(void) { return now_us; }
const char *esp_err_to_name(esp_err_t err) { (void)err; return "injected error"; }
uint32_t esp_get_free_heap_size(void) { return 100000; }
UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t h) { (void)h; return 4096; }
UBaseType_t uxTaskPriorityGet(TaskHandle_t h) { (void)h; return 20; }
int xPortGetCoreID(void) { return 1; }
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return (void *)1; }
BaseType_t xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, unsigned stack,
                                  void *arg, unsigned priority, TaskHandle_t *out, BaseType_t core)
{
    assert(!strcmp(name,"sensor_accel") && stack==6144 && priority==20 && core==1);
    task_fn=fn; task_arg=arg; if(out) *out=(void *)1; return pdPASS;
}
BaseType_t xTaskNotifyFromISR(TaskHandle_t h, uint32_t value, eNotifyAction action, BaseType_t *woken)
{
    assert(in_isr && h==(void *)1 && action==eSetValueWithOverwrite && !pending);
    notification_value=value; pending=true; ++notifications_sent; *woken=pdTRUE; return pdPASS;
}
static void fire_alarm(void)
{
    assert(timer->running && timer->alarm_enabled && !blocked);
    int64_t target=timer->started_us+(int64_t)timer->alarm_count;
    if(now_us<target) now_us=target;
    now_us+=3; // ISR entry latency.
    now_us+=forced_isr_delay;
    if(scenario==MISSED && windows==1 && index_in_window==17) now_us+=600;
    gptimer_alarm_event_data_t event={(uint64_t)(now_us-timer->started_us),timer->alarm_count};
    timer->alarm_enabled=false; // Hardware one-shot, before the ISR runs.
    in_isr=true;
    timer->callbacks.on_alarm(timer,&event,timer->arg);
    if(scenario==DUPLICATE_IRQ) timer->callbacks.on_alarm(timer,&event,timer->arg);
    in_isr=false;
    now_us+=7; // Notification/scheduler delivery latency.
    if(windows==1 && index_in_window==17 && scenario==JITTER) now_us+=200;
    if(windows==1 && index_in_window==17 && scenario==STALE_TOKEN) --notification_value;
}
BaseType_t xTaskNotifyWait(uint32_t entry, uint32_t clear, uint32_t *value, TickType_t ticks)
{
    assert(entry==0 && clear==UINT32_MAX && !in_isr);
    if(!pending && ticks) {
        assert(timer->alarm_enabled && timer->running && !blocked);
        if(windows==1 && index_in_window==17 && (scenario==NO_IRQ || scenario==WINDOW_TIMEOUT)) {
            now_us+=scenario==WINDOW_TIMEOUT ? 300000 : (int64_t)ticks*1000;
            return pdFALSE;
        }
        fire_alarm();
    }
    if(!pending) return pdFALSE;
    *value=notification_value; pending=false; return pdTRUE;
}
esp_err_t gptimer_new_timer(const gptimer_config_t *c, gptimer_handle_t *out)
{
    assert(in_task && c->resolution_hz==1000000 && c->intr_priority==2 &&
           c->clk_src==GPTIMER_CLK_SRC_DEFAULT && c->direction==GPTIMER_COUNT_UP);
    ++new_timers;
    if(scenario==CLOCK_INIT_FAIL && new_timers==1) { *out=NULL; return ESP_ERR_NO_MEM; }
    timer=calloc(1,sizeof(*timer)); assert(timer); *out=timer; return ESP_OK;
}
esp_err_t gptimer_register_event_callbacks(gptimer_handle_t t, const gptimer_event_callbacks_t *c, void *arg)
{ assert(in_task && t==timer && !t->enabled); t->callbacks=*c; t->arg=arg; return ESP_OK; }
esp_err_t gptimer_enable(gptimer_handle_t t)
{ assert(t==timer && !t->enabled); t->enabled=true; return ESP_OK; }
esp_err_t gptimer_disable(gptimer_handle_t t)
{ assert(t==timer && t->enabled && !t->running); t->enabled=false; return ESP_OK; }
esp_err_t gptimer_start(gptimer_handle_t t)
{
    assert(t==timer && t->enabled && !t->running);
    if(scenario==START_DELAY) now_us+=17000; // No pre-call esp_timer epoch is allowed.
    t->running=true; t->started_us=now_us; return ESP_OK;
}
esp_err_t gptimer_stop(gptimer_handle_t t)
{ assert(t==timer && t->running); t->running=false; return ESP_OK; }
esp_err_t gptimer_del_timer(gptimer_handle_t t)
{ assert(t==timer && !t->enabled && !t->running); free(t); return ESP_OK; }
esp_err_t gptimer_get_resolution(gptimer_handle_t t, uint32_t *hz)
{ assert(t==timer); *hz=1000000; return ESP_OK; }
esp_err_t gptimer_get_raw_count(gptimer_handle_t t, uint64_t *count)
{ assert(t==timer && t->running); *count=(uint64_t)(now_us-t->started_us); return ESP_OK; }
esp_err_t gptimer_set_alarm_action(gptimer_handle_t t, const gptimer_alarm_config_t *alarm)
{
    assert(t==timer && !in_isr);
    if(!alarm) { t->alarm_enabled=false; in_window=false; return ESP_OK; }
    assert(!alarm->flags.auto_reload_on_alarm && !t->alarm_enabled);
    if(!in_window) { ++windows; index_in_window=0; in_window=true; }
    ++index_in_window;
    t->alarm_count=alarm->alarm_count; t->alarm_enabled=true;
    if(scenario==FAST_IRQ) fire_alarm(); // Notification arrives before the wait API.
    return ESP_OK;
}
esp_err_t iis3dwb_validate_pins(const iis3dwb_pins_t *p)
{ assert(p && p->sck==5 && p->pipe_cs==33); return ESP_OK; }
void iis3dwb_set_timing_enabled(bool enabled) { (void)enabled; }
acquisition_metric_t iis3dwb_transaction_timing(void) { return (acquisition_metric_t){0}; }
esp_err_t iis3dwb_open(iis3dwb_bus_t *bus, const iis3dwb_pins_t *p, unsigned clock)
{
    assert(!in_isr && !bus->initialized && clock==1000000);
#ifdef TEST_ACCEL_SINGLE
    assert(!p->dual && p->reference_cs==-1);
#else
    assert(p->dual && p->reference_cs==27);
#endif
    ++opens;
    if(scenario==RECOVERY && opens==1) return ESP_FAIL;
    bus->initialized=true; bus->pipe=(void *)1; bus->reference=p->dual ? (void *)2 : NULL;
    return ESP_OK;
}
void iis3dwb_close(iis3dwb_bus_t *bus)
{ assert(bus->initialized && !timer->alarm_enabled); ++closes; *bus=(iis3dwb_bus_t){0}; }
esp_err_t iis3dwb_check(spi_device_handle_t d)
{
    assert(d && !in_isr);
#ifdef TEST_ACCEL_SINGLE
    if(scenario==CHECK_FAIL) return ESP_ERR_INVALID_RESPONSE;
#else
    if(scenario==CHECK_FAIL && d==(void *)2) return ESP_ERR_INVALID_RESPONSE;
#endif
    return ESP_OK;
}
esp_err_t iis3dwb_read(spi_device_handle_t d, float xyz[3])
{
    assert(d && !blocked && !in_isr); ++reads;
    if(in_window && index_in_window==17 && scenario==MISSING) return ESP_ERR_NOT_FINISHED;
    if(in_window && index_in_window==17 && scenario==SPI_TIMEOUT) return ESP_ERR_TIMEOUT;
    if(in_window && windows==1 && index_in_window==1 && scenario==SLOW_READ && d==(void *)1) now_us+=600;
    if(in_window && windows==1 && index_in_window==17 && scenario==COMPLETION_JITTER && d==(void *)1) now_us+=200;
    now_us+=40;
    xyz[0]=in_window ? (float)(sin(2*3.14159265358979323846*40*(index_in_window-1)/256) *
                              (d==(void *)1 ? .02 : .001)) : 0;
    xyz[1]=xyz[2]=0;
    return ESP_OK;
}
esp_err_t flow_state_report_at(flow_state_t state, int64_t ms)
{
    assert(!timer->alarm_enabled && !in_window && (state==FLOW_STATE_FLOW || state==FLOW_STATE_NO_FLOW));
    assert(ms>0 && ms<=now_us/1000);
    ++attempts;
    if(scenario==BACKPRESSURE && state==FLOW_STATE_FLOW && reports==2) {
        if(!blocked) { blocked=true; blocked_timestamp=ms; blocked_reads=reads; }
        assert(ms==blocked_timestamp && reads==blocked_reads);
        if(attempts<5) return ESP_ERR_TIMEOUT;
        blocked=false;
    }
    assert(state==(reports<2 ? FLOW_STATE_NO_FLOW : FLOW_STATE_FLOW));
    ++reports;
    return ESP_OK;
}
static bool skipped_first(void)
{
    return scenario==JITTER || scenario==MISSED || scenario==NO_IRQ || scenario==WINDOW_TIMEOUT ||
           scenario==SLOW_READ || scenario==COMPLETION_JITTER || scenario==STALE_TOKEN;
}
void vTaskDelay(TickType_t ticks)
{
    assert(!timer || (!timer->alarm_enabled && !in_window));
    now_us+=(int64_t)ticks*1000;
    if(ticks==5000) {
        if(scenario==MISSING || scenario==CHECK_FAIL || scenario==SPI_TIMEOUT) {
            assert(closes==1 && reports==0); longjmp(finished,1);
        }
        assert((scenario==RECOVERY && opens==1) || (scenario==CLOCK_INIT_FAIL && new_timers==1));
        assert(reports==0);
    } else if(ticks==1000) {
        assert(scenario==BACKPRESSURE && blocked && reads==blocked_reads);
    } else if(ticks==1 && reports==3) {
        assert(windows==(skipped_first() ? 4U : 3U));
        longjmp(finished,1);
    } else {
        assert(ticks==1 || ticks==20);
        if(ticks==1 && windows==1 && scenario==STALE_BETWEEN) { pending=true; notification_value=17; }
        if(ticks==1 && windows==1 && scenario==FFT_GAP) {
            now_us+=1000000; // FFT/logging gap; no periodic interrupt is left armed.
            unsigned before=notifications_sent;
            gptimer_alarm_event_data_t old={(uint64_t)(now_us-timer->started_us),timer->alarm_count};
            in_isr=true; timer->callbacks.on_alarm(timer,&old,timer->arg); in_isr=false;
            assert(notifications_sent==before && !pending);
        }
    }
}
static void reset(enum scenario selected)
{
    scenario=selected; now_us=1000000; windows=index_in_window=opens=closes=reports=attempts=reads=new_timers=0;
    notifications_sent=forced_isr_delay=0; blocked=pending=in_window=in_isr=false; timer=NULL; in_task=true;
}
static void run(enum scenario selected)
{
    reset(selected);
    assert(sensor_accelerometer_start()==ESP_OK && task_fn && task_arg);
    if(setjmp(finished)==0) task_fn(task_arg);
    assert(!timer->alarm_enabled && !in_window && timer->running);
    acquisition_clock_close(timer->arg);
}
static void clock_boundary_tests(void)
{
    reset(NORMAL);
    acquisition_clock_t c={0}; acquisition_stats_t stats={0};
    assert(acquisition_clock_init(&c)==ESP_OK);
    now_us+=17000;
    uint64_t first;
    assert(acquisition_clock_begin(&c,&first,500,&stats)==ESP_OK && first==17500);
    esp_err_t err;
    assert(acquisition_clock_wait(&c,first,first+128000,500,&stats,&err)==ACQ_OK);
    assert(stats.wake.count==1 && stats.wake.sum_us==10 && stats.irq.sum_us==3 && stats.notification.sum_us==7);
    assert(acquisition_clock_end(&c)==ESP_OK);
    pending=true; notification_value=(uint32_t)first;
    now_us+=1000000;
    assert(acquisition_clock_begin(&c,&first,500,&stats)==ESP_OK && stats.stale_drained==1);
    assert(first==(uint64_t)(now_us-timer->started_us)+500);
    now_us+=UINT32_MAX;
    assert(acquisition_clock_begin(&c,&first,500,&stats)==ESP_OK && first>UINT32_MAX);
    assert(acquisition_clock_wait(&c,first,first+128000,500,&stats,&err)==ACQ_OK);
    assert(acquisition_clock_end(&c)==ESP_OK);
    assert(acquisition_clock_wait(&c,first,first+128000,500,&stats,&err)==ACQ_ARM_LATE);
    assert(stats.arm_late.count==1 && stats.arm_late.max_us==10);
    assert(acquisition_clock_begin(&c,&first,500,&stats)==ESP_OK);
    forced_isr_delay=140000;
    assert(acquisition_clock_wait(&c,first,first+128000,500,&stats,&err)==ACQ_WINDOW_TIMEOUT);
    assert(stats.wake.max_us==140010 && stats.irq.max_us==140003 && stats.notification.max_us==7);
    assert(acquisition_clock_end(&c)==ESP_OK);
    acquisition_clock_close(&c);
    puts("PASS: actual clock rebases after gaps, drains stale work, records IRQ/task latency and handles 32-bit token wrap");
}
int main(void)
{
    run(NORMAL); puts("PASS: complete GPTimer-paced windows feed actual FFT/hysteresis and observation timestamps");
    run(RECOVERY); assert(opens==2); puts("PASS: sensor initialization retries without fabricating states");
    run(CLOCK_INIT_FAIL); assert(new_timers==2); puts("PASS: timer initialization failure retries independently of sensor/networking");
    run(MISSING); puts("PASS: missing sensor data never becomes NO_FLOW and triggers recovery");
    run(CHECK_FAIL); puts("PASS: a required reference sensor never silently degrades to single mode");
    run(SPI_TIMEOUT); puts("PASS: real SPI ESP_ERR_TIMEOUT follows sensor-error recovery, not the timing-overrun path");
    run(DUPLICATE_IRQ); puts("PASS: duplicate/late ISR callbacks are gated rather than accumulating notifications");
    run(JITTER); puts("PASS: excessive task notification latency rejects the window and restarts confirmation");
    run(MISSED); puts("PASS: missed sample deadlines cannot produce rapid catch-up reads");
    run(NO_IRQ); puts("PASS: lost timer notification has a distinct bounded wait timeout and recovers");
    run(WINDOW_TIMEOUT); puts("PASS: complete acquisition-window timeout is distinct from a missed individual sample");
    run(SLOW_READ); puts("PASS: pair-read completion beyond the next deadline rejects the window");
    run(COMPLETION_JITTER); puts("PASS: per-sensor read timing validation retains its original quality tolerance");
    run(STALE_TOKEN); puts("PASS: unexpected notification tokens invalidate the active window");
    run(STALE_BETWEEN); puts("PASS: stale work between windows is drained without poisoning the next observation");
    run(FFT_GAP); puts("PASS: FFT/logging gaps and late callbacks cannot schedule subsequent-window samples");
    run(START_DELAY); puts("PASS: timer initialization latency does not shift the first sampling deadline");
    run(FAST_IRQ); puts("PASS: notification arriving during alarm arming is retained by the subsequent wait");
    run(BACKPRESSURE); assert(attempts==5); puts("PASS: state/time are retained and the timer alarm stays disarmed through backpressure");
    clock_boundary_tests();
    puts("All 20 acquisition/task groups passed.");
    return 0;
}
