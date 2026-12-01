# IIS3DWB acquisition timing investigation

This records the December 1, 2026 timing fix after the user ran the first
integrated firmware on a Feather V2 / ESP32-PICO-V3-02. The user observed both
WHO_AM_I values at 0x7b, successful networking/replay, no communication errors,
and approximately 13 rejected windows/s at 1 MHz SPI or 11.8/s at 4 MHz,
with a 160 MHz CPU. **The replacement has not been timed on physical hardware.**
Builds and deterministic host tests do not establish that the observed hardware
problem is resolved.

## What the code review establishes

| Finding | Evidence and interpretation |
| --- | --- |
| First-deadline phase mismatch | The previous task took `started = esp_timer_get_time()` before `esp_timer_start_periodic()`. IDF computes its alarm from a later clock read inside that API. Preemption between these reads can make a correctly delivered first alarm appear late against the caller's earlier epoch. This is a verified logical vulnerability; its frequency on the board is unknown. |
| Cross-core window-boundary race | Previous `esp_timer_stop()` did not wait for an already-running callback. IDF 5.5.6 explicitly provides `esp_timer_stop_blocking()` for that case. A CPU0 callback could notify CPU1 after its stale-notification drain and poison the next window. The race exists in the previous code; the supplied generic logs cannot prove how often it occurred. |
| Low acquisition priority / indirect timer dispatch | Acquisition already used CPU1 but priority 5. Its sample notification originated in the shared `ESP_TIMER_TASK`, normally CPU0, where Wi-Fi priority 23 could delay it. CPU1 preemption could add notification latency too. These are verified dependencies, not measured latency values. |
| Short interrupt-driven SPI overhead | Each dual sample used four queued/interrupt-driven transactions: status and six-byte XYZ for each sensor. IDF documents queue/ISR/context-switch overhead and recommends polling for short transactions. Polling removes this scheduling dependency but consumes CPU during each transfer. |
| Insufficient diagnostics | Several unrelated timing checks returned the same `ESP_ERR_TIMEOUT`. Detailed timing printed only after successful classification, so complete failure could hide all useful timing data. These are verified observability defects. |

The small improvement from a fourfold SPI clock increase is consistent with
scheduling/transaction overhead being important. It is not a measurement of the
dominant cause. Occurrence before connection does not eliminate Wi-Fi scanning
or driver activity: Wi-Fi is started before the sensor task. Connected MQTT
cannot be the sole cause. NVS/flash operations and cache stalls remain possible
sources of occasional misses. FFT runs after acquisition, not concurrently with
it in this task; the old callback race could nevertheless contaminate the next
window after FFT. The replacement keeps all FFT/logging outside armed sampling.

The 125 us tolerance was not relaxed. It is 25% of the configured 500 us period;
widening it would not fix sample uniformity or the scheduling dependencies.

Relevant primary references:

- Installed IDF 5.5.6: `components/esp_timer/src/esp_timer.c`,
  `esp_timer_start_periodic`, `esp_timer_stop`, `esp_timer_stop_blocking`.
- [ESP-IDF SPI polling and bus acquisition](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32/api-reference/peripherals/spi_master.html#polling-transactions).
- [ESP-IDF GPTimer alarms, ISR callbacks and cache safety](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32/api-reference/peripherals/gptimer.html).

### Previous timeout paths

The old `acquire()` explicitly assigned `ESP_ERR_TIMEOUT` for:

1. Zero/multiple notifications, early/late wake-up, or wake interval error.
2. Per-sensor read-completion interval/phase error.
3. Read completion at/after the next sample deadline.

It also propagated sensor/SPI API errors. `iis3dwb.c` separately returned
`ESP_ERR_TIMEOUT` if software reset did not clear after 20 checks with 10 ms
delays. The SPI driver has its own queue/result/bus/polling timeout paths.
These must not be mistaken for sample-quality failures. Finally,
`flow_state_report_at()` returns `ESP_ERR_TIMEOUT` for a full state queue; that
is producer backpressure, not an acquisition failure, and retains state/time.

## Updated acquisition architecture

```text
CPU1 GPTimer: free-running 1 MHz counter, one one-shot alarm at a time
    -> IRQ priority 2: capture alarm/count, notify owner task, return
CPU1 acquisition task, priority 20
    -> validate notification/deadline
    -> reserve PIPE device -> polling status + XYZ burst -> release
    -> reserve REF device  -> polling status + XYZ burst -> release
    -> validate individual read intervals/phase and pair deadline
    -> arm the next ABSOLUTE deadline; never perform catch-up reads
after N complete pairs: disarm alarm -> verify registers -> FFT/classifier
    -> existing timestamped state queue -> existing NVS/MQTT pipeline
```

`acquisition_clock_init()` runs inside the pinned task, including first callback
registration, so the interrupt is allocated on the owner CPU. The counter is
enabled/running across windows; alarms are disarmed during FFT, logging, recovery
and queue retries. Each window drains stale work and derives its first deadline
from the current hardware counter, independent of timer start/API latency.
Subsequent deadlines are `first + sample_index * period`, never `now + period`.

The callback performs only internal-RAM field stores and
`xTaskNotifyFromISR(..., eSetValueWithOverwrite, ...)`. It gates duplicate/late
callbacks and returns the scheduler wake flag. The task validates both the
notification's low 32-bit deadline token and the full 64-bit IRQ alarm/count;
token wrap after about 71.6 minutes is handled. Same-core ownership and one-shot
arming ensure there is no concurrent writer when the task reads IRQ metadata.

`gptimer_set_alarm_action()` arms each absolute deadline; the task blocks in
`xTaskNotifyWait()` for at most 20 ms. This timeout is an upper safety bound,
not a 20 ms sampling period. An expired deadline is never rearmed for a burst
of immediate reads. Each complete pair must finish before the next deadline.

All sensor SPI transactions use `spi_device_polling_transmit()`, with DMA
disabled and small stack buffers. An explicit device reservation wraps only its
status+XYZ pair. Holding the pipe reservation while accessing reference would
block the other device; the implementation releases before alternating, even
on errors. No transaction, FFT, logging or memory allocation runs in the ISR.
There is no per-sample/window heap allocation and no spin until a software
sampling deadline; polling is limited to the short SPI transfers.

Priority 20 is above the usual lwIP priority 18 and application workers at 5,
and below Wi-Fi 23. Wi-Fi remains on CPU0. Blocking waits give other tasks/idle
time within each period; a one-tick delay between windows also gives the idle
watchdog an opportunity. Unicore builds use CPU0 and need separate capacity
validation. Polling does not depend on SPI interrupt scheduling; SPI initialization
still occurs on the acquisition core. No global esp_timer affinity is changed.

Required selections are automatic when SPI sensing is selected:

- `CONFIG_GPTIMER_ISR_CACHE_SAFE=y`
- `CONFIG_GPTIMER_ISR_HANDLER_IN_IRAM=y` (selected by cache safety)
- `CONFIG_GPTIMER_CTRL_FUNC_IN_IRAM=y`

ISR context is allocated in internal RAM. GPTimer holds the normal APB power
management lock when applicable. CPU frequency is not changed. Cache-safe ISR
execution cannot make flash-resident task/SPI/FFT code run during flash stalls;
late windows are still rejected when task execution resumes.

## Diagnostics and failure categories

Enable `Water flow node > SPI accelerometer settings > Enable accelerometer
diagnostic logging`, interval 5 seconds. New settings:

| Setting | Symbol | Default |
| --- | --- | --- |
| Acquisition task priority | `CONFIG_FLOW_ACCEL_TASK_PRIORITY` | 20, range 6–21 |
| Collect detailed SPI transaction timing | `CONFIG_FLOW_ACCEL_TIMING_DIAGNOSTICS` | Enabled when diagnostics enabled |

Detailed SPI timing adds two `esp_timer_get_time()` reads per transaction.
Disable that setting to compare its overhead; sample validation and other
statistics remain active. With detailed timing off, `spi=0.0/0` means unmeasured,
not instantaneous transfers. No serial logging occurs inside acquisition.

| Reason | Meaning |
| --- | --- |
| `clock_api` | GPTimer configuration/counter/arming API failed |
| `notify_timeout` | No notification within the bounded task wait |
| `stale_notification` | Unexpected token, pre-deadline IRQ, or inconsistent IRQ metadata |
| `wake_late` | Task wake latency above 125 us but below a whole period |
| `arm_late` | The next absolute alarm deadline already passed before arming; no catch-up read attempted |
| `missed_sample` | ISR/task delivery at least a whole sampling period late |
| `read_deadline` | Complete single/dual read reached the next sample deadline |
| `sample_jitter` | Per-sensor completion interval or drift from its first read exceeds 125 us |
| `window_timeout` | The complete window's absolute end budget elapsed |
| `spi_error` | Actual SPI/bus API error, including its own `ESP_ERR_TIMEOUT` |
| `data_missing` | No fresh sensor output available |
| `data_invalid` | Wrong identity/configuration, invalid status or clipping |
| `classifier_error` | Numerical/classifier validation failed |

Counters are cumulative since boot. `attempts = valid + invalid` counts acquisition
attempts after initialization; initialization failures have separate counters.
`samples` is the number of complete valid XYZ pairs before failure, not partially
read axes/sensors. Out-of-window stale notifications are counted as
`stale_drained`; they do not invalidate fresh data. Active-window unexpected
notifications do invalidate the window. Sensor faults reinitialize both devices
after three failed attempts; timing misses do not reset healthy sensors. Clock
API failures reinitialize only the clock. All invalid windows break classifier
confirmation and submit no state.

Timing metrics are average/maximum wall time since boot, in microseconds:

- `irq`: hardware deadline to driver's ISR counter capture.
- `notify`: IRQ counter capture to the task reading the hardware counter.
- `wake`: hardware deadline to that task counter read, including both above.
- `arm_late`: how late an alarm was already past due when arming was attempted.
- `spi`: each individual polling transaction, including pre/post-window checks;
  includes preemption, and excludes explicit device-reservation wait.
- `pair`: one complete pipe/reference reading attempt, including reservations;
  failures contribute their elapsed time too.
- `interval_error`: absolute per-sensor completion interval error against 500 us.
- `FFT_avg/max`: classification processing time after the alarm is disarmed.
- `effective_hz`: `(complete_pairs - 1) * 1e6 / completion_span` for the most
  recent attempt with at least two complete pairs. It is host read timing, not
  proof of the accelerometer's native ODR, anti-aliasing or synchronized samples.

Logs also include acquisition duration, valid percentage, task CPU/priority,
stack free high-water bytes and free heap. If every attempt fails, summaries
still print. A raw `api=ESP_OK` next to a timing rejection means the API calls
succeeded but measurement timing did not; it does not make that window valid.

Expected output schema (placeholders, **not measured results**):

```text
sensor_accel: Acquisition: CPU1 priority=20 GPTimer 1MHz one-shot IRQ2, polling SPI; CPU frequency unchanged
sensor_accel: windows attempts=... valid=... invalid=... valid_pct=... samples=.../256 reason=... stale_drained=...
sensor_accel: failures clock=... notify_timeout=... stale=... wake_late=... arm_late=... missed=... read_deadline=... jitter=... window_timeout=...
sensor_accel: failures spi=... missing=... data=... classifier=... init_errors=... clock_errors=... sensor_errors=... overruns=...
sensor_accel: us avg/max wake=... irq=... notify=... arm_late=... spi=... pair=... interval_error=...
sensor_accel: acquire=...us FFT_avg/max=...us effective_hz=... core=1 priority=20 stack_free=...B heap_free=...B
```

## Next physical hardware test

1. Use the same wiring and 4 MHz SPI that already detected both sensors. Keep
   the CPU at **160 MHz** for the first comparison. Select dual SPI, priority 20,
   diagnostics on, detailed SPI timing on, interval 5 seconds.
2. Keep **2000 Hz, N=256, 150–1000 Hz, ON=10000/OFF=7000 micro-g, 3 windows,
   reference correction on, scale=1000**. Do not tune the classifier while
   investigating timing. Retain actual local Wi-Fi/ThingsBoard credentials.
3. In an exported IDF 5.5.6 PowerShell prompt, run the following manually. Replace
   COMx with the board port. Close an existing serial monitor before flashing.

```powershell
Copy-Item -LiteralPath sdkconfig -Destination ("sdkconfig.local.before-overrun-" + (Get-Date -Format yyyyMMdd-HHmmss))
idf.py -B build "-DSDKCONFIG=sdkconfig" "-DIDF_TARGET=esp32" menuconfig
idf.py -B build build
idf.py -B build -p COMx flash
idf.py -B build -p COMx monitor
```

4. Confirm CPU1/priority20/GPTimer/polling startup, both WHO values, IP, SNTP
   and MQTT. Record at least five minutes of timing summaries with normal
   networking. Valid windows should increase steadily and invalid windows should
   be uncommon; that outcome is not yet established. Compute the valid percentage
   over the test interval from counter deltas as well as the lifetime value.
5. Test a Wi-Fi disconnect/reconnect and controlled flow transitions. Verify NVS
   buffering, original timestamps, replay/PUBACK removal, heartbeats and sensor
   recovery. Note counter changes around flash/NVS writes or reconnects.
6. Interpret dominant counters: large `irq` points to interrupt masking/stalls;
   large `notify` with small `irq` points to task scheduling/cache stalls; high
   `spi`/`pair` points to transfer/CPU/preemption cost; `arm_late` or interval
   jitter shows lost scheduling margin. These are diagnostic directions, not
   conclusive attribution without a scope/logic analyzer or scheduler trace.
7. Only then optionally compare **Component config > ESP System Settings > CPU
   frequency > 240 MHz**, keeping all other values unchanged. Rebuild/flash
   manually and repeat. Also compare detailed SPI timing off if marginal. Do
   not compensate by relaxing timing checks or reducing the sampling frequency.

No flash, NVS erase, commit or push was performed automatically. The build
matrix uses fake credentials in isolated ignored configs, including optional
4 MHz/160 MHz and 4 MHz/240 MHz comparison profiles.

## Remaining acquisition/algorithm limits

The known LPF2 ODR/20 (~1333 Hz) versus 2 kHz host sampling aliasing problem is
unchanged. FFT normalization, XYZ combination, reference correction, thresholds,
hysteresis and sensor registers are unchanged. The two sensors are read
sequentially with independent native clocks. Host read timestamps cannot establish
native sample synchronization. FFT/logging/recovery/backpressure create gaps;
unobserved flow changes during those gaps cannot be reconstructed.

If this implementation still cannot sustain valid windows under normal load,
the next acquisition design should explicitly evaluate native-ODR FIFO batching.
The native rate is about 26.667 kHz, not 2 kHz. Maintaining the current FFT bins
requires designed anti-alias filtering and resampling to a measured 2 kHz
timebase; simply draining every thirteenth FIFO entry changes rate/filtering.
Both sensors' oscillator/phase differences, FIFO service latency and overflow
detection must be addressed. Overflow must invalidate data and resynchronize
windows. Watermark/data-ready interrupts may require additional INT1/INT2 wiring;
polling FIFO status is another design with a bounded service budget. None of
these changes is silently introduced by this timing fix.
