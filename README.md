# Water flow node firmware

Purdue EPICS non-invasive water-flow monitor. The ESP32 manages sensor state,
historical events, Wi-Fi and ThingsBoard Cloud. Sensing technologies report only
`FLOW` or `NO_FLOW`; cloud code is independent of their measurement algorithm.

Uses **ESP-IDF v5.5.6**, C and the supplied FreeRTOS. Target: **esp32**, Adafruit
ESP32 Feather V2, ESP32-PICO-V3-02, 8 MB flash, 2 MB PSRAM. This firmware fits
internal RAM and does not require PSRAM initialization. Native single/dual
IIS3DWB sensing is implemented; its thresholds require physical calibration.
Battery sensing and the final MSP430 UART protocol remain unfinished hardware
interfaces. **Default mock mode generates test data.**

## Architecture and files

```text
mock / UART / SPI (IIS3DWB -> FFT -> classifier)
            |
   reading queue (32, RAM)
            |
   state task: baseline + transition filtering
            |
   persistent NVS event store (128 records)
            |
   telemetry worker --> MQTT QoS 1 --> ThingsBoard
            ^               |
            +--- remove only after PUBACK

heartbeat task --> newest-only RAM mailbox --> MQTT QoS 0
Wi-Fi reconnect task --> IP --> SNTP --> verified TLS MQTT
```

| Files under `main/` (matching `.h` for each `.c`, except `app_main.c`) | Responsibility |
| --- | --- |
| `app_main.c` | Ordered startup, persistent boot identity, visible failures |
| `flow_types.c` | Sensor-independent enum and versioned event type |
| `flow_state.c` | Nonblocking submission, baseline, transition filtering, persistence retry |
| `event_storage.c` | Mutex-protected NVS queue, state recovery, timestamp resolution, PUBACK removal |
| `wifi_manager.c` | Wi-Fi station, reconnect attempts every 5 seconds, IP and RSSI |
| `wifi_auth.c` | Personal or PEAP/MSCHAPv2 Enterprise station configuration and credential setup |
| `time_sync.c` | SNTP after IP acquisition, validated epoch/monotonic clock anchor |
| `mqtt_manager.c` | TLS, automatic reconnect, one in-flight event, heartbeat sends |
| `heartbeat.c` | Health collection every 300 seconds by default |
| `battery.c` | Explicit mock or unavailable status; future hardware boundary |
| `sensor_mock.c` | Periodic synthetic transitions |
| `sensor_uart.c`, `sensor_line_parser.c` | UART1 transport and replaceable temporary parser |
| `sensor_accelerometer.c` | Timed acquisition task, diagnostic counters, recovery and backpressured state submission |
| `acquisition_clock.c`, `acquisition_timing.c` | CPU-local one-shot GPTimer scheduling, window validation and reason-specific timing statistics |
| `iis3dwb.c` | Native SPI2 driver, identity/configuration verification and XYZ acquisition |
| `flow_classifier.c` | DC removal, Hamming/FFT band power, reference subtraction and confirmed hysteresis |
| `board_pins.c` | Shared package-aware console/memory protection, preserving UART GPIO7/8 support |
| `Kconfig.projbuild`, `CMakeLists.txt` | Application settings and component dependencies |

Root `CMakeLists.txt` defines `water_flow_node`; `sdkconfig.defaults` provides safe
defaults; `partitions.csv` reserves historical NVS separately from Wi-Fi NVS.
`sdkconfig.ci` has deliberately nonfunctional network build fixtures. `tests/`
contains host fault/recovery tests and sensor build profiles. The hello-world
source, README and example test have been replaced. Existing Git metadata and
local flash-test artifacts are preserved.

Sensor/state tasks never call networking APIs. One telemetry worker owns MQTT
connection and in-flight state; callbacks pass small notifications through a
queue, avoiding callback/enqueue mutex deadlocks and fast-PUBACK races. Storage
has its own mutex. Network failures do not restart the board. Heartbeat sends can
block the telemetry worker for a bounded socket timeout while sensing continues.

## Configure and build

Install ESP-IDF **v5.5.6** with ESP32 tools and use its exported shell (on Windows,
the ESP-IDF PowerShell prompt or your installation's `export.ps1`). Use the
installation's Python, CMake and Ninja. From this repository:

```powershell
idf.py set-target esp32
idf.py menuconfig
idf.py build
```

Under **Water flow node**, configure:

| Setting | Default / action |
| --- | --- |
| Wi-Fi authentication mode | **WPA/WPA2 Personal** by default; select Enterprise for account-based Wi-Fi |
| Wi-Fi SSID | Empty; enter the selected network's 2.4 GHz SSID locally |
| Wi-Fi password | Personal mode only; enter the hotspot/home Wi-Fi password locally |
| Enterprise username / password | Enterprise mode only; empty local account credentials |
| Enterprise outer identity override | Optional; blank uses the Enterprise username |
| Enterprise authentication-server certificate hostname | Optional; obtain the matching server hostname from network IT |
| ThingsBoard hostname | `mqtt.thingsboard.cloud` (hostname only) |
| ThingsBoard MQTT TLS port | `8883` |
| ThingsBoard device access token | Empty; enter your device's token locally |
| Heartbeat interval | `300` seconds |
| SNTP server | `pool.ntp.org`; change for an internal server if required |
| Sensor source | **MOCK**; choose UART or integrated SPI sensing explicitly |
| Mock state interval | `30` seconds |
| Mock battery readings | Enabled for mock sensing: 3910 mV, 78%; disable for real operation |

Create/select a ThingsBoard Cloud device and obtain its access token. The token
is the MQTT username; no MQTT password is needed. TLS verifies broker hostname
and certificate using the ESP-IDF certificate bundle. MQTT starts after Wi-Fi
and valid SNTP time so certificate time validation can succeed. Permit DNS,
SNTP UDP/123 and MQTT TLS TCP/8883. The configured port must serve TLS; plaintext
MQTT is not enabled. See the [ThingsBoard Cloud MQTT connection guide](https://thingsboard.io/docs/paas/reference/mqtt-api/getting-connected/)
and [ESP-IDF v5.5 MQTT documentation](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32/api-reference/protocols/mqtt.html).

For a local `sdkconfig` left over from hello-world, verify these settings because
defaults do not override existing selections:

- Serial flasher config: **8 MB** flash.
- Partition Table: **Custom partition table CSV**, `partitions.csv`.
- Component config / mbedTLS: **Certificate Bundle** enabled.
- Component config / ESP-MQTT: **Report deleted messages** enabled; outbox
  expiration defaults to 300000 ms.

`sdkconfig`, backups, local configs, `build*` directories and firmware artifacts
are ignored. **Never put real credentials in `sdkconfig.defaults`, `sdkconfig.ci`,
source, documentation or commits.** Menuconfig stores plaintext secrets locally
and compiles them into firmware; protect configuration and build artifacts.
Production provisioning, flash encryption and secure boot remain deployment work.

### Hotspot/home Wi-Fi and Purdue PAL3.0

For a home router or phone hotspot, run `idf.py menuconfig`, open **Water flow
node -> Wi-Fi authentication mode**, and select **WPA/WPA2 Personal**. Enter
**Wi-Fi SSID** and **Wi-Fi password**, save, exit and run `idf.py build`.
The existing symbols `CONFIG_FLOW_WIFI_SSID` and `CONFIG_FLOW_WIFI_PASSWORD` keep
their meaning. An existing local configuration defaults to Personal mode.

To switch from a hotspot to PAL3.0:

1. Run `idf.py menuconfig` from an exported ESP-IDF 5.5.6 shell.
2. Open **Water flow node -> Wi-Fi authentication mode** and select
   **WPA2-Enterprise (PEAP/MSCHAPv2)**.
3. Set **Wi-Fi SSID** to `PAL3.0`. This remains a shared configurable setting;
   no Purdue SSID is compiled into source or portable defaults.
4. Enter your own **Enterprise username** and **Enterprise password** locally.
   PAL3.0 uses Purdue **Career Account** credentials. Leave **Enterprise outer
   identity override** empty to use the same username for outer identity and
   inner authentication, unless network IT specifies otherwise.
5. Recommended: set **Enterprise authentication-server certificate hostname**
   to the RADIUS/EAP server hostname confirmed by Purdue IT. ESP-IDF checks the
   certificate hostname; do not assume an Android domain-suffix value is an
   exact authentication-server hostname.
6. Save, exit and run `idf.py build`. Flash manually only when ready. Startup
   logs `Wi-Fi authentication mode: WPA2-Enterprise`; after IP acquisition the
   same SNTP, MQTT/TLS, sensing, buffering and heartbeat pipeline continues.

Purdue's [published PAL3.0 configuration guidance](https://kcc.business.purdue.edu/Faq/Item/803)
specifies PEAP/MSCHAPv2 and Career Account credentials. Confirm current server
certificate/trust and device-access requirements with Purdue IT; a successful
firmware build does not establish compatibility with a live campus network.
The ESP32 requires a 2.4 GHz access point. This implementation supports
password-based PEAP/MSCHAPv2, rather than client-certificate EAP-TLS.

Enterprise mode always enables the ESP-IDF CA certificate bundle for the EAP
server chain. A configured server hostname adds name validation; leaving it
blank checks the CA chain without binding it to the intended authentication
server, and logs a warning. A private/unbundled CA requires configuring the
ESP-IDF trust bundle with network IT. EAP certificate date checks follow the
SDK's TLS configuration; joining Wi-Fi precedes the first SNTP synchronization.
MQTT still waits for valid SNTP time and verifies its own server certificate.
No certificate-verification bypass or automatic Personal fallback is added.

To return to phone-hotspot testing, select **WPA/WPA2 Personal**, change the
SSID back to the hotspot name, re-enter **Wi-Fi password**, save and rebuild.
Switching modes takes effect after installing/restarting the rebuilt firmware.
Hidden mode-specific settings may be removed when Kconfig saves the other mode.

**Never commit Career Account credentials**, including outer identities, to
source, `sdkconfig.defaults`, test profiles, documentation or Git. New Enterprise
settings are stored in the same ignored local `sdkconfig`; its backups and
firmware/build output also need protection. Passwords, usernames, identities,
access tokens and SSIDs are not included in the application's auth-mode logs.

Clean build without deleting existing output:

```powershell
idf.py -B build-clean "-DIDF_TARGET=esp32" build
```

Build the fully linked network implementation with fake build-only credentials
using a separate local configuration:

```powershell
idf.py -B build-network "-DSDKCONFIG=sdkconfig.local.network" "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.ci" "-DIDF_TARGET=esp32" build
```

For UART/accelerometer compile checks, append `;tests/sdkconfig.uart` or
`;tests/sdkconfig.accelerometer` to that defaults list, with a distinct build
directory and local sdkconfig for each. The UART fixture selects Feather V2 RX
GPIO7 and disabled TX (`-1`). Normal builds do not load CI fixtures.

## Flash and monitor (after resolving the separate host issue)

No flashing or host/USB/MD5 workaround is part of this change. When ready, use your
actual port in an exported shell:

```powershell
idf.py -p COM_PORT flash
idf.py -p COM_PORT monitor
```

For alternate output, include the same `-B build-directory` option. Exit monitor
with `Ctrl+]`. The layout has a 2 MB factory app at `0x10000` and 128 KB
`flow_events` NVS at `0x210000`; no OTA slots. Preserve the history partition's
offset/size in future upgrades. Initialization errors never automatically erase NVS.

## State events and delivery

The first known observation establishes and persists a baseline, without flow
telemetry. Later actual changes create events:

```text
UNKNOWN -> NO_FLOW   baseline only
NO_FLOW -> NO_FLOW   no event
NO_FLOW -> FLOW      one event
FLOW    -> FLOW      no event
FLOW    -> NO_FLOW   one event
```

Last observed state survives reboot, including after the queue drains. Repeated
states after reboot do not create duplicate transitions. `UNKNOWN` is rejected;
unavailable sensing must not become `NO_FLOW`. A change while unpowered is detected
at the next observation; its actual change time while unpowered is unknown.

Topic `v1/devices/me/telemetry`, QoS 1, retain disabled:

```json
{"ts":1791295200000,"values":{"flow_state":"FLOW"}}
```

```json
{"ts":1791298800000,"values":{"flow_state":"NO_FLOW"}}
```

`ts` is Unix epoch milliseconds at observation, not reconnect/replay time. Every
transition commits before publication. The oldest timestamped event sends first.
Successful enqueue is **not** delivery: removal waits for `MQTT_EVENT_PUBLISHED`
(broker PUBACK). ESP-MQTT retransmits its in-flight QoS1 message on reconnect;
expired outbox messages retry from NVS. See [ESP-MQTT acknowledgement and retransmission behavior](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32/api-reference/protocols/mqtt.html).
PUBACK confirms broker receipt, not downstream rule-chain storage or dashboard
rendering. Delivery is **at least once**: an ACK/power-loss race can replay the
same timestamp/state. Downstream counting must tolerate duplicates.

### Persistence and timestamp limits

- Each event has its own versioned NVS blob, so a change does not rewrite the
  whole queue. A small state/sequence checkpoint commits before acknowledged
  deletion. A boot counter writes once per boot. NVS manages key-level recovery
  and wear.
- Before first SNTP sync, records contain a boot ID and monotonic observation
  time. Sync during that boot lets the firmware backdate and persist their epoch
  timestamp. No event publishes before valid sync in the current boot, even with
  a timestamp from an earlier boot. Once synced, the local monotonic clock keeps
  time through Wi-Fi outages; SNTP refreshes the anchor.
- **Without an RTC, reboot before first sync destroys the epoch/monotonic
  relationship for those unsynchronized records.** They remain stored, count as
  buffered and produce a startup error diagnostic. Replay skips them so later
  valid events proceed. No fabricated timestamps or silent deletion. An automatic
  export/recovery workflow is a TODO; an RTC or agreed unknown-time cloud policy
  is needed to close this limitation.
- Capacity is **128 persisted events**, a **32-reading RAM queue** and the state
  worker's pending reading. At capacity/on write failure, the worker retains its
  pending reading and retries each second. Producers receive backpressure and
  retry before later readings. Existing history is never overwritten. An
  indefinite outage cannot have an unbounded lossless queue: UART has a finite
  RX buffer and no flow control, so prolonged saturation can lose UART input.
  Final hardware needs source retry/flow control and an agreed overflow policy.
- Power loss can lose readings still in RAM before commit. Software cannot make
  failed flash durable. Unknown record versions or storage initialization errors
  stop startup without erasing history. Validate flash/GC and power-loss recovery
  on the physical board before field deployment.

## Heartbeats and battery

Every 5 minutes by default, independently of state changes, QoS0 health telemetry
uses the same topic with server-assigned time:

```json
{"battery_percent":78,"battery_voltage":3.91,"wifi_rssi":-55,"uptime_s":86400,"buffered_events":0,"battery_mock":true}
```

RSSI uses `esp_wifi_sta_get_ap_info()`. Uptime uses the ESP timer and resets on
reboot. `buffered_events` counts persisted unresolved and in-flight records until
acknowledged removal, excluding RAM readings awaiting commit. Mock battery data
has `battery_mock: true`. Disable mocking to report unavailable battery voltage
and percentage as `null`, with `battery_mock: false`. Unavailable RSSI is `null`.

Heartbeats never enter NVS or the MQTT outbox. Offline/failed heartbeats are
discarded; a one-element RAM mailbox holds only the newest sample until checked.
The first heartbeat is due one configured interval after boot.

## Sensors and mock testing

**Mock:** select MOCK in menuconfig. Startup warns that readings are synthetic.
It reports `NO_FLOW` immediately, then alternates states every configured interval.
For a new store, the initial observation is the baseline; the first event follows
one interval later. Use a separate ThingsBoard test device for synthetic data.

**UART:** select UART and configure RX, optional TX and baud. On the
[Adafruit ESP32 Feather V2](https://learn.adafruit.com/adafruit-esp32-feather-v2/pinouts),
the header labeled **RX is GPIO7**, and **TX is GPIO8**. Recommended one-way
connection with another ESP32 (3.3 V logic):

```text
Other ESP32 TX  --->  Feather V2 RX / GPIO7
Other ESP32 GND --->  Feather V2 GND
```

Leave Feather TX unconnected for this one-way input. In `idf.py menuconfig`, open
**Water flow node** and set:

- **Sensor source**: `UART: temporary FLOW/NO_FLOW line protocol`
- **UART1 RX GPIO**: `7` (`CONFIG_FLOW_UART_RX_GPIO=7`)
- **UART1 optional TX GPIO**: `-1` (`CONFIG_FLOW_UART_TX_GPIO=-1`)
- **UART baud rate**: `115200` (`CONFIG_FLOW_UART_BAUD=115200`)

UART1, 115200 baud, 8N1 and no flow control remain unchanged. RX still defaults
to unconfigured (`-1`); TX defaults to disabled (`-1`). If a return path is later
needed, GPIO8 is the labeled Feather TX pin and may be configured explicitly.

Validation reads the ESP32 package ID and permits GPIO7/8 only on the detected
**ESP32-PICO-V3-02**. On that package, GPIO6/11 (flash), GPIO9/10 (PSRAM), and
unavailable/internal GPIO16/17/18/23 remain blocked even with PSRAM software
disabled. GPIO1/3 remain blocked for the console. Other/unknown ESP32 packages
retain the conservative GPIO6-11 block and GPIO16/17 protection. See Espressif's
[PICO series pin mapping, sections 2.2.3 and 2.4](https://www.espressif.com/sites/default/files/documentation/esp32-pico-v3-02_datasheet_en.pdf).
RX must also pass the ESP-IDF valid-GPIO check; enabled TX must be output-capable
and different from RX. Verify strapping pins/peripheral conflicts for other pin
choices. The final TI electrical interface has not been defined.

Temporary protocol: exact, case-sensitive ASCII lines `FLOW` or `NO_FLOW`, each
terminated with an actual newline byte. CRLF also works. Unknown, binary and
overlong lines discard through newline; parsing spans reads. Duplicate valid
lines do not create events. Replace `sensor_line_parser.c` and transport handling
when the ultrasonic team agrees on framing, integrity checks, source timestamps
and acknowledgements.

**SPI accelerometer:** one Feather handles both sensing and networking. Select
single pipe sensing or dual pipe/background sensing in menuconfig; no second
ESP32 or UART wire is required. See wiring, configuration and limitations below.

Task-context producers use `flow_state_report(state)` or
`flow_state_report_at(state, monotonic_ms)` with `esp_timer_get_time() / 1000`.
On `ESP_ERR_TIMEOUT`, retain the state and original measurement time and retry
`flow_state_report_at()` before later data. `ESP_OK` means accepted into RAM,
not durable yet. ISR producers need an ISR-to-task handoff. New sensing methods
do not require cloud changes.

## Integrated IIS3DWB SPI sensing

The port follows the current dual-accelerometer algorithm in
[`src/RefrenceThreshold_Current/Arduino`](https://github.com/Sopita04/Water-Runtime-Accelerometer/blob/74afaf78788432f93c1ca1f55ceb14be04b3506f/src/RefrenceThreshold_Current/Arduino),
commit **`74afaf78788432f93c1ca1f55ceb14be04b3506f`** of
`Sopita04/Water-Runtime-Accelerometer`. That repository is used as a mathematical
reference and is not modified. This project remains native C/FreeRTOS ESP-IDF.
The FFT implementation is the vendored C subset of
[KISS FFT 131.1.0](https://github.com/mborgerding/kissfft/tree/8f47a67f595a6641c566087bf5277034be64f24d),
BSD-3-Clause, with its copyright/license under `third_party/kissfft/`.
No Arduino framework or component-registry download is needed.

### Wiring: Feather V2 and IIS3DWB

Use 3.3 V logic and a common ground. The table applies to 3.3 V-compatible
breakouts; check the breakout's power-input label and requirements. For a bare
IIS3DWB follow the ST supply/decoupling and reserved-pad requirements.
Mount the pipe sensor securely on the pipe and the reference sensor on a
representative background support, not the pipe. Mechanical mounting affects
the calibration. The same three bus signals go to both sensors in dual mode.

| Connection | ESP32 GPIO | Feather V2 physical label | Pipe IIS3DWB | Reference IIS3DWB (dual only) |
| --- | ---: | --- | --- | --- |
| Supply | — | `3V` | 3.3 V supply / VDD and VDD_IO | Same supply |
| Ground | — | `GND` | GND | GND |
| SPI clock | 5 | `SCK` | SPC / SCK | SPC / SCK |
| SPI MOSI | 19 | `MO` | SDI / MOSI | SDI / MOSI |
| SPI MISO | 21 | `MI` | SDO / MISO | SDO / MISO |
| Pipe select | 33 | `D33` / `33` | CS | — |
| Reference select | 27 | `D27` / `27` | — | CS |
| Interrupts | — | No connection | INT1/INT2 unused | INT1/INT2 unused |

These defaults match the
[Adafruit Feather V2 pinout](https://learn.adafruit.com/adafruit-esp32-feather-v2/pinouts).
SPI2 routes through the GPIO matrix, so the generic ESP32 default SPI pins
18/23 are not used. CS lines idle high. GPIO5 is a boot strap; the attached
sensor clock input must not force it low during reset. Keep wires short.

The shared board guard preserves console GPIO1/3 and the PICO memory/unavailable
pin protections described in the UART section. SPI additionally accepts only
exposed Feather header pins and excludes onboard NeoPixel/power GPIO0/2,
LED13, battery ADC35, button38 and flash-voltage strap GPIO12. All signals must
be distinct; SCK/MOSI/CS must be output-capable, and MISO must be input-capable.
The reference CS is checked only in dual mode. GPIO7/8 keep their existing
package-aware UART handling; the sensor-source choice enables one source at a time.

### Menuconfig: single and dual

Run `idf.py menuconfig`, then:

1. **Water flow node → Sensor source → SPI: integrated IIS3DWB accelerometer sensing**.
2. **Water flow node → SPI accelerometer settings → Accelerometer configuration**:
   choose **Single accelerometer (pipe)**, or
   **Dual accelerometers (pipe and background reference)**.
3. In **SPI accelerometer settings**, use the values below. The reference CS,
   correction switch and scale appear only in dual mode. The diagnostic interval
   appears only when diagnostic logging is enabled.
4. Configure the existing Personal/Enterprise Wi-Fi mode and ThingsBoard token
   locally as described above. Save; do not commit credentials or firmware binaries.

| Setting / Kconfig symbol | Single | Dual |
| --- | ---: | ---: |
| SPI SCK / `FLOW_SPI_SCK_GPIO` | 5 | 5 |
| SPI MOSI / `FLOW_SPI_MOSI_GPIO` | 19 | 19 |
| SPI MISO / `FLOW_SPI_MISO_GPIO` | 21 | 21 |
| Pipe CS / `FLOW_SPI_PIPE_CS_GPIO` | 33 | 33 |
| Reference CS / `FLOW_SPI_REFERENCE_CS_GPIO` | Not used | 27 |
| SPI clock / `FLOW_SPI_CLOCK_HZ` | 1000000 Hz, mode 0 | Same |
| Sampling / `FLOW_ACCEL_SAMPLE_HZ` | 2000 Hz (500 us) | Same |
| FFT / `FLOW_ACCEL_FFT_SAMPLES` | 256 | Same |
| Band low/high / `FLOW_ACCEL_BAND_LOW_HZ`, `FLOW_ACCEL_BAND_HIGH_HZ` | 150 / 1000 Hz | Same |
| FLOW ON / `FLOW_ACCEL_ON_THRESHOLD_UG` | 10000 micro-g RMS = 0.010 g | Same |
| FLOW OFF / `FLOW_ACCEL_OFF_THRESHOLD_UG` | 7000 micro-g RMS = 0.007 g | Same |
| Confirmation / `FLOW_ACCEL_REQUIRED_WINDOWS` | 3 windows | Same |
| Reference correction / `FLOW_ACCEL_REFERENCE_CORRECTION` | Not used | Enabled |
| Reference scale / `FLOW_ACCEL_REFERENCE_SCALE_MILLI` | Not used | 1000 = 1.0 |
| Diagnostics / `FLOW_ACCEL_DIAGNOSTICS` | Off by default; enable for calibration | Same |
| Diagnostic interval / `FLOW_ACCEL_DIAGNOSTIC_INTERVAL_S` | 5 seconds when enabled | Same |
| Acquisition task priority / `FLOW_ACCEL_TASK_PRIORITY` | 20, CPU1 | Same |
| Detailed SPI timing / `FLOW_ACCEL_TIMING_DIAGNOSTICS` | Enabled when diagnostics enabled | Same |

All symbols have the `CONFIG_` prefix in sdkconfig. Existing
`CONFIG_FLOW_SENSOR_ACCELEROMETER` is preserved. MOCK remains the project default.
To return to testing, change **Water flow node → Sensor source** to **MOCK**,
or **UART** with RX `7`, TX `-1`, baud `115200`; SPI settings then disappear.

### Mathematics, timing and faults

Each valid window collects XYZ in g with +/-2 g sensitivity **0.000061 g/LSB**.
For each axis, remove its mean, apply the symmetric Hamming window
`0.54 - 0.46*cos(2*pi*i/(N-1))`, and run an unscaled forward FFT.
Sum `|FFT[k]|^2` within the inclusive band, double positive-frequency bins except
Nyquist, divide by `N*N*mean(window^2)`, then add the three axes' powers in g^2.
Single mode uses `sqrt(pipe_power)`. Dual correction uses
`sqrt(max(0, pipe_power - scale*reference_power))`; disabled correction uses
pipe RMS but still requires a healthy reference sensor in dual mode.

FLOW requires RMS strictly above ON for three consecutive valid windows;
NO_FLOW requires RMS strictly below OFF for three. Other windows reset the
qualifying count and keep the state. The internal initial hysteresis state is
NO_FLOW, matching the reference; it is reported only after a valid window,
and FLOW still requires confirmation. Invalid windows report no state and break
confirmation. The state task retains its existing baseline/duplicate filtering.

The dedicated task runs on core 1 (core 0 for a unicore build), configurable
priority **20**, with a 6144-byte stack. It registers its GPTimer ISR on that same
core. A free-running 1 MHz hardware counter supplies absolute sample deadlines;
one-shot alarm interrupts send ISR-safe task notifications. No SPI, FFT or logs
run in the ISR. The task blocks until each alarm, then performs short native SPI
polling transfers. Each device reserves the bus for its own status+XYZ reads,
and releases it before switching to the other chip select.

The alarm is disarmed before FFT, logging, recovery and backpressure. The counter
keeps running without periodic interrupts, and every window gets a fresh absolute
starting deadline. Old notifications are drained at the boundary; unexpected
notifications during a window are rejected. There are no catch-up samples.
FFT/window/plan and XYZ buffers allocate once; approximately 11 KB single / 14 KB
dual plus stack/TCB, counters and driver/timer overhead are needed at N=256.
N=1024 uses more RAM. PSRAM is not required. Six FFTs run sequentially in dual mode.

At 1 MHz, two sensors' status+XYZ transfers need at least **144 us** of wire
time per 500 us sample period, or **36 us at 4 MHz**, plus driver/scheduling
overhead. The user reported frequent overruns with the previous software-timer
implementation at both speeds. CPU load and timing of this replacement have
**not yet been measured on hardware**. Every sample is checked
against its deadline and preceding sample: lateness/jitter above 25% of a period
(125 us at 2 kHz), variable per-sensor read-completion intervals/phase,
stale/lost notifications, late alarm arming, or completion beyond the next
sample deadline invalidate the whole window. The task counts overruns and yields
one FreeRTOS tick between windows. Processing/logging create gaps between 128 ms
windows; confirmation latency is at least 384 ms with the defaults, plus gaps.
Read-completion timestamps bound host scheduling/SPI timing; they are not native
sensor data-ready timestamps and cannot remove the native-ODR sampling uncertainty.

WHO_AM_I (`0x7b`) and critical configuration registers are verified at startup
and both ends of every window. Missing fresh data, bus errors, bad readback and
full-scale clipping invalidate a window. Startup failures retry every five
seconds. Three consecutive sensor/data failures reinitialize both sensors;
timing misses skip windows without repeatedly resetting healthy hardware.
There is no reboot loop or dual-to-single fallback. No invalid data becomes
NO_FLOW. Wi-Fi, heartbeats and previously buffered MQTT replay continue.

`flow_state_report_at()` receives the last XYZ read's monotonic completion time.
If its queue is full, acquisition stops while that exact state/time is retried;
later observations cannot overtake it. The pending observation is still RAM and
can be lost on power loss before NVS commit. Sensing is unobserved during long
backpressure/fault/recovery gaps. MQTT, NVS, telemetry keys and dashboard behavior
remain unchanged; raw acceleration/FFT data is never sent to ThingsBoard.

### Aliasing and calibration limitations

The [IIS3DWB datasheet](https://www.st.com/resource/en/datasheet/iis3dwb.pdf)
(DS12569 Rev 8, sections 9.11–9.17) confirms fixed native ODR about 26.667 kHz,
`CTRL1_XL=0xa2` (+/-2 g, LPF2), `CTRL3_C=0x44` (BDU/auto-increment), and
`CTRL8_XL=0x40` (LPF2 ODR/20, about 1333 Hz). Those reference settings are kept;
the driver additionally resets/verifies the sensor, explicitly selects XYZ and
disables I2C. The 1333 Hz cutoff exceeds the 1000 Hz host Nyquist limit, so
out-of-band vibration can alias into the detection band. Software reads select
native output samples; they are not FIFO-based anti-aliased decimation. The two
sensors are read sequentially and are not synchronized in phase.

A future improvement is native-ODR FIFO acquisition with a designed low-pass
filter and decimation, or a lower LPF2 cutoff with a reduced detection band and
fresh calibration. For example, ODR/45 is about 593 Hz and would attenuate the
current upper band; changing it is an algorithm/calibration change, not a drop-in
fix. No such change is silently applied here. Timer/driver jitter acceptance and
Wi-Fi coexistence still require measurement on the actual board.

Enable diagnostics and record pipe/reference/detection RMS for controlled
no-flow, known flow rates and external vibration, using the final mounting.
Choose ON above measured background and OFF below ON with useful separation;
enter micro-g RMS (multiply g RMS by 1000000). Adjust confirmation and reference
scale only with measured evidence. Current defaults are experimental, not a
validated production calibration. Verify temperature, clipping and aliasing too.

Expected monitor messages (format examples; measured values vary):

```text
sensor_accel: Sensor mode: SPI IIS3DWB dual; SCK=5 MO=19 MI=21 CS=33/27 clock=1000000Hz mode0
iis3dwb: Pipe WHO_AM_I=0x7b (expected 0x7b)
iis3dwb: Reference WHO_AM_I=0x7b (expected 0x7b)
sensor_accel: IIS3DWB ready: dual (both sensors required), +/-2g, CTRL1=0xa2 CTRL3=0x44 CTRL8=0x40
sensor_accel: Pipe RMS=... g Ref RMS=... g Detection RMS=... g Peak=... Hz FLOW
sensor_accel: Acquisition: CPU1 priority=20 GPTimer 1MHz one-shot IRQ2, polling SPI; CPU frequency unchanged
sensor_accel: windows attempts=... valid=... invalid=... valid_pct=... samples=.../256 reason=... stale_drained=...
sensor_accel: failures clock=... notify_timeout=... stale=... wake_late=... arm_late=... missed=... read_deadline=... jitter=... window_timeout=...
sensor_accel: us avg/max wake=... irq=... notify=... arm_late=... spi=... pair=... interval_error=...
sensor_accel: acquire=...us FFT_avg/max=...us effective_hz=... core=1 priority=20 stack_free=...B heap_free=...B
```

Diagnostics are local and rate-limited (default five seconds), outside sampling.
Errors are also rate-limited. Single mode omits the reference RMS. Unplugged
hardware produces an initialization/invalid-window message, not a fabricated state.
Counters and diagnostics also print when no window succeeds. Detailed SPI timing
adds two clock reads per transaction and can be disabled while retaining window
validation. See [the acquisition timing investigation and next hardware test](docs/acquisition-timing.md)
for verified defects, hypotheses, all failure reasons and diagnostic definitions.

### Configure, build, flash and monitor manually

From this repository in the **ESP-IDF v5.5.6 exported PowerShell environment**:

```powershell
idf.py --version
# Keep the existing esp32 target and local sdkconfig/credentials.
idf.py -B build "-DSDKCONFIG=sdkconfig" "-DIDF_TARGET=esp32" menuconfig
idf.py -B build build
# Only when you are ready: replace COMx with your board's port.
idf.py -B build -p COMx flash
idf.py -B build -p COMx monitor
```

Do not run `erase-flash`; existing NVS/partitions are preserved. No automated
flash/erase/commit/push is part of this integration. For repeatable compile-only
validation with isolated fake credentials:

```powershell
python tests/run_host_tests.py
$env:IDF_PY_BUILD_JOBS = "1"
python tests/build_matrix.py
# Optional single profile:
python tests/build_matrix.py --profile spi-dual-enterprise
# Optional 4 MHz SPI / 240 MHz CPU comparison, fake credentials only:
python tests/build_matrix.py --profile spi-dual-4mhz-240-personal
```

The matrix uses ignored `sdkconfig.local.matrix-*`, `build-matrix-*` directories
and logs, plus `build-matrix-results/results.json`; it preserves the real
`sdkconfig`. Do not deploy its deliberately nonfunctional test credentials.
See [validation documentation](docs/validation.md) for build sizes/results and
the hardware-validation checklist. Future power work may use FIFO/interrupt
batching, tuned CPU frequency or coordinated networking; deep sleep and Wi-Fi
duty cycling are not implemented in this change.

## Verification

With Python and a GCC-compatible host compiler:

```powershell
python tests/run_host_tests.py
```

Tests compile the actual state worker, NVS store, parser, MQTT worker and Wi-Fi
authentication layer with `-Wall -Wextra -Werror` and deterministic API fakes.
Twelve pipeline/MQTT groups
cover baseline/deduplication, timestamps, FIFO/full queue, reboot/counters, storage
failure and checkpoint/deletion power-loss boundaries, unresolved/corrupt records,
backpressure, parser recovery, reconnect/in-flight handling, publication failure,
outbox expiry, fast PUBACK, failed acknowledged-event removal, callback overflow,
and disposable heartbeats. Eight additional authentication profiles cover Personal
mode and field limits, empty/oversize SSIDs, Enterprise credentials and identity
fallback/override, empty credentials and cleanup after each EAP setup failure.
Four UART pin-validation groups additionally check PICO GPIO7/8, protected
memory/console/unavailable pins, GPIO capability masks, RX/TX overlap and disabled
TX, and conservative behavior on other/unknown package IDs.
These use synthetic inputs without any real network/account credentials.
Accelerometer tests additionally execute the actual SPI driver, classifier and
sensor task with deterministic hardware/timer fakes: pin validation, register
verification, signed XYZ conversion, fault recovery, late/incomplete windows,
queue retries, and single/dual/correction-disabled operation. An independent
double-precision DFT reproduces the sensing reference mathematics and checks
FFT normalization, all supported lengths, band selection, XYZ addition and the
Nyquist bin. Synthetic classifications also traverse the actual state/NVS code.
Fakes do not emulate flash GC, real concurrent
scheduling, radio, TLS or ThingsBoard. See [validation results](docs/validation.md)
for exact ESP32 build commands, image sizes and test scope.

When physical flashing is available, test on a **test device**:

1. Observe assigned IP, time sync, MQTT connection and alternating ThingsBoard
   events; verify heartbeats and the mock battery marker.
2. With UART, send baseline, repeated `FLOW`, then `NO_FLOW`; check only changes.
3. After sync, disable Wi-Fi, generate transitions and restore it; verify original
   timestamps, ordered replay and queue drainage.
4. Reboot with timestamped events queued; verify replay/state recovery. Separately
   test boot-before-sync and the documented unresolved-time limitation.
5. Test broker loss, rejected credentials, outbox expiration and power cuts at
   storage/ACK boundaries. Check no reboot loop or history overwrite.

## Hardware and deployment TODOs

- Finalize MSP430/EVM430-FR6047 framing, electrical interface, pins, flow control,
  sensor availability and timestamp ownership.
- Validate SPI acquisition timing, filtering and flow calibration on the mounted
  hardware; define arbitration if sensing sources ever run together.
- Define battery divider/monitor, ADC configuration, calibration and charge curve;
  implement the unavailable branch in `battery_read()`.
- Resolve pre-sync reboot timestamps with an RTC or agreed cloud policy; add a
  service/export workflow for retained unresolved records.
- Validate capacity, flash endurance, brownouts, clock drift and networking on the
  actual Feather V2; tune overflow behavior against the sensor's delivery contract.
- Define provisioning, token rotation and physical-device protection. OTA, deep
  sleep and long-term power optimization remain future work.
