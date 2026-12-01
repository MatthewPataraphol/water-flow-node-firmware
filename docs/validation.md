# Validation record

For the current acquisition timing fix, expanded build matrix and hardware
limits, see [Real-time acquisition overrun fix](#real-time-acquisition-overrun-fix-december-1-2026)
and the [timing investigation / next hardware test](acquisition-timing.md).
Earlier entries record validation at their stated dates.

Validated October 28, 2026 with the installed ESP-IDF **5.5.6**, its Python 3.13
environment, Xtensa GCC 14.2.0, CMake 3.30.2 and Ninja 1.12.1. All profiles target
**esp32**, use **8 MB** flash, custom `partitions.csv` and project version **0.1.0**.
The ESP-IDF environment included `ESP_ROM_ELF_DIR` from the installed tools.

No physical device was flashed, monitored or otherwise accessed. No Wi-Fi,
ThingsBoard or real sensor connectivity was claimed. Non-secret build fixtures
ensure that Wi-Fi/TLS/MQTT code is compiled and linked, even without real
credentials. The linked network ELF contains `esp_wifi_connect`,
`esp_mqtt_client_enqueue`, `esp_crt_bundle_attach` and `esp_netif_sntp_init`.

## ESP-IDF build results

| Configuration | Exit code | Application bytes | Application partition free |
| --- | --- | --- | --- |
| Mock sensing + mock battery + complete networking | 0 | 962944 (`0xeb180`) | 54% of 2 MB |
| UART sensing + unavailable battery + complete networking | 0 | 983088 (`0xf0030`) | 53% of 2 MB |
| Accelerometer boundary + unavailable battery + complete networking | 0 | 962608 (`0xeb030`) | 54% of 2 MB |

All three ended with `Project build complete.` No compiler warnings, compiler
errors or CMake warnings appear in the final build logs. The mock/network profile
was cleaned with `fullclean` immediately before the final build; the other two
used fresh build directories. The initial safe-default build also passed.

Bootloader in all profiles: `0x6590` bytes, with `0xa70` bytes (9%) free before
the partition table. The event partition is 128 KB at `0x210000`.

Reproduce in an exported ESP-IDF shell (PowerShell syntax):

```powershell
idf.py -B build-network "-DSDKCONFIG=sdkconfig.local.network" "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.ci" "-DIDF_TARGET=esp32" fullclean build
idf.py -B build-uart "-DSDKCONFIG=sdkconfig.local.uart" "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.ci;tests/sdkconfig.uart" "-DIDF_TARGET=esp32" build
idf.py -B build-accelerometer "-DSDKCONFIG=sdkconfig.local.accelerometer" "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.ci;tests/sdkconfig.accelerometer" "-DIDF_TARGET=esp32" build
```

`fullclean` applies only to its selected build directory. Existing local sdkconfig
files override defaults, so use fresh filenames when changing profiles. The CI
SSID/password/token values are deliberately nonfunctional test fixtures. These
build profiles must be reconfigured with real local credentials before use.

Final local logs, intentionally ignored by Git:

- `build-network-validation.log`
- `build-uart-validation.log`
- `build-accelerometer-validation.log`

## Host tests

Command: `python tests/run_host_tests.py`. Exit code **0**. Both executables compile
with GCC and `-std=c11 -Wall -Wextra -Werror` against the actual application C
sources. **All 11 groups passed.**

| Group | Verified behavior |
| --- | --- |
| State changes | Initial baseline, duplicate suppression, captured timestamps, recovered state after drained-queue reboot |
| Persistent capacity/replay | 128 records, no overwrite on full store, ordered replay, slot reuse, sequence and boot counters |
| Storage failure/power loss | Failed event/checkpoint writes retain history; reboot after checkpoint but before deletion preserves state/event |
| Unsynchronized events | Same-boot backdating persists; previous-boot unresolved records remain stored and cannot block newer valid history |
| Invalid records | Incompatible record length fails initialization without erase |
| Sensor backpressure | RAM queue is bounded, submission is nonblocking, rejected states can be retried |
| UART parser | Exact state names, CRLF, byte-at-a-time input, embedded NUL rejection, overlong-line recovery |
| MQTT reconnect | Wi-Fi/SNTP startup gates, no duplicate application enqueue on reconnect, unmatched ACK ignored, matching PUBACK required |
| MQTT retries | Enqueue failure, outbox expiry, ACK arriving before enqueue returns, repeated NVS removal failure without republishing |
| Heartbeats | Offline discard, newest-sample overwrite, QoS0 failed send never retried |
| Callback overflow | Rebuild MQTT client and replay while preserving unsent records |

The NVS fake models atomic individual key writes, not real flash pages, garbage
collection or brownouts. Callback tests exercise deterministic interleavings,
not actual multithreaded scheduling. Radio, DHCP, DNS, SNTP transport, broker TLS
trust, credentials, sensor wiring and ThingsBoard ingestion require subsequent
hardware testing. See the README for those procedures and known limitations.

## Change inventory

- Updated: `CMakeLists.txt`, `main/CMakeLists.txt`, `README.md`,
  `sdkconfig.defaults`, `sdkconfig.ci`.
- Added: `.gitignore`, `partitions.csv`, `main/Kconfig.projbuild`,
  `main/app_main.c`, `docs/validation.md`.
- Added `.c`/`.h` module pairs under `main/`: `flow_types`, `flow_state`,
  `event_storage`, `wifi_manager`, `time_sync`, `mqtt_manager`, `heartbeat`,
  `battery`, `sensor_mock`, `sensor_uart`, `sensor_line_parser`,
  `sensor_accelerometer`.
- Added: `tests/run_host_tests.py`, `tests/sdkconfig.uart`,
  `tests/sdkconfig.accelerometer`, `tests/host/test_pipeline.c`,
  `tests/host/test_mqtt.c`, and minimal test-only API headers under
  `tests/host/include/`.
- Removed obsolete example files: `main/hello_world_main.c`,
  `pytest_hello_world.py`.
- Adjusted ignored local `sdkconfig` to use the custom partition table and MQTT
  deletion notifications. Build-generated local configurations and outputs are
  ignored. Git repository metadata and the existing flash-test artifact remain.

## Wi-Fi authentication update (November 10, 2026)

Added compile-time selection of WPA/WPA2 Personal or WPA2-Enterprise
PEAP/MSCHAPv2. Personal remains the default and keeps the existing SSID/password
symbols. No real campus account credentials are present in source, documentation,
configuration templates or tests. Build configurations/output remain ignored.

New menuconfig settings under **Water flow node**:

| Symbol | Purpose |
| --- | --- |
| `CONFIG_FLOW_WIFI_AUTH_PERSONAL` | Default Personal choice |
| `CONFIG_FLOW_WIFI_AUTH_ENTERPRISE` | Enterprise choice; enables required SDK supplicant/TLS support |
| `CONFIG_FLOW_WIFI_ENTERPRISE_USERNAME` | Inner account username; empty default |
| `CONFIG_FLOW_WIFI_ENTERPRISE_IDENTITY` | Optional outer identity; blank uses username |
| `CONFIG_FLOW_WIFI_ENTERPRISE_PASSWORD` | Account password; empty default |
| `CONFIG_FLOW_WIFI_ENTERPRISE_SERVER_NAME` | Optional certificate hostname; empty default |

`CONFIG_FLOW_WIFI_SSID` is shared. `CONFIG_FLOW_WIFI_PASSWORD` is visible in
Personal mode. Switching modes requires rebuilding/restarting firmware; Kconfig
can remove hidden mode-specific settings when saving the other mode.

The Enterprise setup uses `esp_eap_client.h` from the explicit `wpa_supplicant`
component dependency. Exact APIs:

- `esp_eap_client_set_eap_methods(ESP_EAP_TYPE_PEAP)`
- `esp_eap_client_set_identity()`
- `esp_eap_client_set_username()`
- `esp_eap_client_set_password()`
- `esp_eap_client_use_default_cert_bundle(true)`
- `esp_eap_client_set_domain_name()` (configured hostname, otherwise `NULL`)
- `esp_wifi_sta_enterprise_enable()`
- `esp_wifi_sta_enterprise_disable()` on setup failure to clear partial settings

The installed IDF 5.5.6 supplicant defaults PEAP's inner authentication to
MSCHAPv2 (`components/wpa_supplicant/src/eap_peer/eap.c`). The TTLS phase-2 API
is not used to configure PEAP. The station remains `WIFI_MODE_STA`; Enterprise
sets `WIFI_AUTH_WPA2_ENTERPRISE` as the scan threshold and keeps the PSK/password
field empty. EAP setup runs after `esp_wifi_set_config()` and before
`esp_wifi_start()`. Both modes retain `WIFI_STORAGE_RAM`, existing reconnection,
IP events, RSSI APIs and SNTP startup. The public Wi-Fi API, MQTT, SNTP, flow/NVS,
heartbeat and mock-sensor implementations are unchanged.

Trust checks use the built-in CA bundle. A configured name adds hostname
validation; with a blank name only the CA chain is checked. ESP-IDF's hostname
API is not an Android-style domain-suffix configuration. Obtain the correct
authentication-server name/trust requirements from network IT. This update
does not certify a live PAL3.0 connection. No board was flashed or accessed.

`python tests/run_host_tests.py` passed the original **11 pipeline/MQTT groups**
and **8 authentication profiles**, all compiled with `-Wall -Wextra -Werror`.
The new tests check Personal behavior and maximum fields, empty/oversize SSIDs,
Enterprise identity fallback/override, a password longer than the PSK field,
empty credential rejection, trust API setup, and cleanup after every failing
EAP setup step. These fakes do not perform an actual EAP/TLS handshake.

Both ESP32 builds completed with exit **0**, `Project build complete.`, and no
compiler or CMake warnings in their final logs:

| Wi-Fi mode | Application bytes | Application partition free |
| --- | --- | --- |
| WPA/WPA2 Personal | 963120 (`0xeb230`) | 54% of 2 MB |
| WPA2-Enterprise | 998048 (`0xf3aa0`) | 52% of 2 MB |

Inspection of `wifi_auth_apply()` in the Personal ELF confirmed it returns
`ESP_OK` without EAP calls. The Enterprise ELF includes all eight EAP setup and
cleanup APIs listed above. Both profiles retain mock sensing and the full
ThingsBoard TLS implementation; no physical connectivity was tested.

Builds use ESP-IDF 5.5.6, target `esp32`, 8 MB flash, the existing partition
layout and synthetic compile-only credentials. Host commit-memory pressure
required sequential builds with `IDF_PY_BUILD_JOBS=1` after parallel attempts
ran out of host memory. Current local configurations are `sdkconfig.local.wifi-personal`
and `sdkconfig.local.wifi-enterprise`; the Enterprise fixture defaults are in
ignored `sdkconfig.local.wifi-enterprise.defaults`. Real local `sdkconfig` is
not replaced by these validation profiles.

Commands in the exported ESP-IDF shell (PowerShell; the local Enterprise defaults
file contains synthetic fixtures and is intentionally not in Git):

```powershell
$env:IDF_PY_BUILD_JOBS = "1"
idf.py -B build-wifi-personal "-DSDKCONFIG=sdkconfig.local.wifi-personal" "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.ci" "-DIDF_TARGET=esp32" build
idf.py -B build-wifi-enterprise "-DSDKCONFIG=sdkconfig.local.wifi-enterprise" "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.ci;tests/sdkconfig.enterprise;sdkconfig.local.wifi-enterprise.defaults" "-DIDF_TARGET=esp32" build
```

Final ignored logs are `build-wifi-personal-validation.log` and
`build-wifi-enterprise-validation.log`. To configure a real account, use local
menuconfig as documented in the README, rather than modifying portable fixtures.

Changed files: `main/wifi_auth.c`, `main/wifi_auth.h`, `main/wifi_manager.c`,
`main/CMakeLists.txt`, `main/Kconfig.projbuild`, `README.md`, `docs/validation.md`,
`tests/run_host_tests.py`, `tests/host/test_wifi_auth.c`,
`tests/host/include/esp_wifi.h`, `tests/host/include/esp_eap_client.h`,
`tests/host/include/wifi_auth_test_config.h`, and `tests/sdkconfig.enterprise`.

## Feather V2 UART pins (November 12, 2026)

Replaced the generic UART GPIO6-11 rejection with package-aware validation in
`sensor_uart_validate_pins()`. The public SDK `esp_efuse_get_pkg_ver()` accessor
reads the package ID; no eFuses are written. Only the SDK's
`EFUSE_RD_CHIP_VER_PKG_ESP32PICOV302` package enables GPIO7/8, matching Feather
V2's labeled RX/TX. Refer to the linked Adafruit pinout and Espressif PICO
datasheet in the README for the package-specific wiring.

Validation, before any UART driver configuration or pin routing:

1. RX must pass `GPIO_IS_VALID_GPIO()`.
2. TX must be `-1`, or pass `GPIO_IS_VALID_OUTPUT_GPIO()` and differ from RX.
3. GPIO1/3 (console) and GPIO16/17 remain rejected in both directions.
4. Detected PICO-V3-02 additionally rejects GPIO6/11 (flash), GPIO9/10 (PSRAM),
   and unavailable/internal GPIO18/23. GPIO16/17/18/23 are not exposed on this
   package. Protection does not depend on whether the PSRAM driver is enabled.
5. Other/unknown ESP32 package IDs retain the original GPIO6-11 block, so the
   GPIO7/8 exception cannot be applied accidentally to a generic ESP32.

All existing host tests passed: **11 state/storage/parser/MQTT groups** and
**8 Wi-Fi authentication profiles**. All **4 new UART pin-validation groups**
also passed, compiled against the actual `sensor_uart.c` validator with
`-std=c11 -Wall -Wextra -Werror`. Tests exercise GPIO7/8 in both directions,
RX7 with TX disabled, console/flash/PSRAM/unavailable pins, input-only pins,
invalid/negative/oversize GPIOs, RX/TX overlap and eight other/unknown package IDs.
GPIO/eFuse API fakes do not test a physical UART signal or the board's eFuses.

The UART compile profile now selects RX GPIO7, TX `-1` and default baud 115200.
UART1, 8N1, no flow control and exact `FLOW`/`NO_FLOW` newline-delimited parsing
remain unchanged. Production RX default is still unconfigured (`-1`), and
default TX is still disabled (`-1`). One-way wiring: other ESP32 TX to Feather
RX/GPIO7, with GND to GND and Feather TX unconnected. No board was flashed.

The fresh **ESP-IDF 5.5.6 / esp32** UART build completed with exit **0** and
`Project build complete.` Application size: **983632 bytes (`0xf0250`)**, with
53% of the 2 MB application partition free. Final build log has no compiler or
CMake warnings/errors. The selected configuration was UART RX=7, TX=-1,
baud=115200, 8 MB flash, using synthetic networking credentials in a separate
ignored local configuration. The real local `sdkconfig` was not modified.

```powershell
$env:IDF_PY_BUILD_JOBS = "1"
idf.py -B build-feather-uart "-DSDKCONFIG=sdkconfig.local.feather-uart" "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.ci;tests/sdkconfig.uart" "-DIDF_TARGET=esp32" build
python tests/run_host_tests.py
```

Build directory/configuration and `build-feather-uart-validation.log` remain
ignored. Validation covers compilation and simulated package/GPIO inputs;
physical UART signaling requires subsequent board testing.

Changed files: `main/sensor_uart.c`, `main/sensor_uart.h`, `main/CMakeLists.txt`,
`main/Kconfig.projbuild`, `README.md`, `docs/validation.md`, `tests/sdkconfig.uart`,
`tests/run_host_tests.py`, `tests/host/test_uart_pins.c`,
`tests/host/include/esp_err.h`, `tests/host/include/driver/gpio.h`,
`tests/host/include/esp_efuse.h`, and `tests/host/include/soc/efuse_defs.h`.

## Integrated SPI accelerometer sensing (December 1, 2026)

Implemented in the existing local ESP-IDF repository, starting from clean
`main` at `7c57c394821889c8b714c657da018e69044c744f`. No sensing-team files were
modified, no commit/push was made, and no board was flashed or NVS erased.
The real local sdkconfig is preserved; only isolated fake build profiles are used.

### Algorithm and dependencies

Primary reference: [`Sopita04/Water-Runtime-Accelerometer`,
`src/RefrenceThreshold_Current/Arduino`](https://github.com/Sopita04/Water-Runtime-Accelerometer/blob/74afaf78788432f93c1ca1f55ceb14be04b3506f/src/RefrenceThreshold_Current/Arduino),
commit `74afaf78788432f93c1ca1f55ceb14be04b3506f` (current dual-sensor version).
The native C implementation preserves the reference mean removal, symmetric
Hamming window, unscaled FFT, one-sided band-power normalization, Nyquist
handling, XYZ summation, reference power subtraction/clamp, strict hysteresis
and three-window confirmation. Thresholds remain experimental: ON=10000 micro-g,
OFF=7000 micro-g, N=256, Fs=2000 Hz, inclusive band 150–1000 Hz, scale=1.0.

KISS FFT 131.1.0 C subset is vendored at commit
`8f47a67f595a6641c566087bf5277034be64f24d`, with BSD-3-Clause copyright/license.
It has no Arduino or ESP-IDF-version-specific API dependencies; the same float
implementation is compiled by host GCC and the ESP32 toolchain. Plans and
out-of-place buffers allocate once. Only powers of two 128–1024 are accepted,
avoiding KISS FFT's generic-radix/in-place temporary-allocation paths.
The upstream source and license are linked in `third_party/kissfft/README.md`.

Differences from the Arduino implementation:

- Native SPI2 GPIO-matrix driver, independent hardware CS, mode 0 / 1 MHz;
  no Arduino framework, ArduinoFFT, Serial1 or separate UART transmitter.
- Float FFT instead of double; independent double DFT comparisons check the
  numerical result on identical synthetic inputs, with 2e-5 relative tolerance
  plus 2e-10 absolute tolerance on band power.
- A blocking high-resolution timer notification replaces unrestricted busy
  waiting. Every sample deadline and interval is checked; invalid windows reset
  confirmation and submit nothing. FFT/logging and a one-tick yield create gaps.
- Read-only identity/config verification, sensor reset, explicit XYZ/I2C-disable,
  fresh-data/clipping checks and bounded retry replace the permanent startup halt.
  Dual mode requires both sensors even when correction is disabled.
- Valid classifications submit to the existing state task at the last sample's
  monotonic time. Backpressure retains state/time and stops later acquisition.
  Existing NVS, QoS1 PUBACK removal, TLS, SNTP and telemetry formats are unchanged.

Register settings verified against the
[IIS3DWB DS12569 Rev 8 datasheet](https://www.st.com/resource/en/datasheet/iis3dwb.pdf):
WHO_AM_I=0x7b, CTRL1_XL=0xa2, CTRL3_C=0x44, CTRL4_C=0x04,
CTRL6_C=0x00, CTRL8_XL=0x40. A 200 ms filter-settling wait follows configuration.
The native ODR is about 26.667 kHz and the preserved LPF2 cutoff is ODR/20,
about 1333 Hz. This exceeds host Nyquist at 2 kHz and can alias. The host does
not consume/decimate the native FIFO. Future FIFO acquisition with a designed
anti-alias filter, or lower LPF2/reduced band plus recalibration, remains hardware
work. The README explains why ODR/45 (~593 Hz) changes the existing useful band.

### Wiring and configuration

Verified against the [Adafruit Feather V2 pinout](https://learn.adafruit.com/adafruit-esp32-feather-v2/pinouts)
and [ESP32-PICO package mappings](https://www.espressif.com/sites/default/files/documentation/esp32-pico-v3-02_datasheet_en.pdf).

| Signal | GPIO | Feather physical label | Single | Dual |
| --- | ---: | --- | --- | --- |
| SCK | 5 | SCK | Pipe SPC/SCK | Shared with reference |
| MOSI | 19 | MO | Pipe SDI | Shared with reference |
| MISO | 21 | MI | Pipe SDO | Shared with reference |
| Pipe CS | 33 | D33 / 33 | Pipe CS | Pipe CS |
| Reference CS | 27 | D27 / 27 | Unused | Reference CS |
| Power | — | 3V | 3.3 V-compatible supply | Both sensors |
| Ground | — | GND | Common ground | Both sensors |

INT1/INT2 are unused; use the sensor/breakout manufacturer's supply/decoupling
requirements. Do not externally force SCK/GPIO5 low at reset (boot strap).
SPI blocks console/memory/unavailable pins, all overlaps, input-only outputs,
onboard-device pins and flash-voltage strap GPIO12. UART GPIO7/8 behavior is
preserved using the shared package-aware helper and all existing pin tests.

Exact menu path: `Water flow node > Sensor source > SPI: integrated IIS3DWB
accelerometer sensing`, then `Water flow node > SPI accelerometer settings >
Accelerometer configuration > Single accelerometer (pipe)` or
`Dual accelerometers (pipe and background reference)`. Defaults are the wiring
above, 1 MHz, 2000 Hz, 256 samples, 150/1000 Hz, 10000/7000 micro-g RMS,
3 windows; dual correction enabled, scale 1000 thousandths. Diagnostics are off
by default, with a five-second interval when enabled. The README lists every
Kconfig symbol, units, calibration procedure and manual build/flash/monitor command.

Startup rejects invalid ON/OFF relationships, unsupported FFT sizes, empty or
invalid/Nyquist-exceeding bands, and sample rates outside 1000–2000 Hz or not
dividing 1000000 into integer microseconds. Kconfig hides irrelevant settings;
MOCK remains the default and all existing Wi-Fi symbols remain intact.

### Tests

Before changes: all **23** existing groups/profiles passed. After changes,
the runner builds actual C with `-std=c11 -Wall -Wextra -Werror`, using
deterministic fakes for ESP-IDF/FreeRTOS interfaces. Coverage comprises:

| Suite | Groups / profiles | Checks |
| --- | ---: | --- |
| State/NVS/parser | 8 | Existing 7 plus synthetic FFT results through real queue/NVS, duplicate filtering and retained backpressured timestamp |
| MQTT | 4 | Existing reconnect, gating, PUBACK, callback overflow, outbox and heartbeat fault tests |
| UART pins | 4 | Existing PICO GPIO7/8 and conservative fallback/direction/reserved-pin checks |
| Wi-Fi authentication | 8 | Existing Personal and Enterprise behavior and failure cleanup |
| Classifier | 8 | Invalid configuration, four FFT lengths, DC/Hamming normalization, XYZ, in/out-of-band signals, peak, Nyquist, non-bin-centered leakage, correction/clamp/disable, strict hysteresis, confirmation, invalid data |
| IIS3DWB driver | 3 | Real driver SPI protocol, pins, signed conversion, WHO/config, missing/floating/clipped data, bus/device/reset failures and cleanup |
| Accelerometer task | 27 | 9 each in single, dual and correction-disabled dual: timed acquisition, startup recovery, missing sensor, required-sensor failure, missed timer notifications, excessive wake/read-completion jitter, slow SPI and exact state/time backpressure |

The final host suites finished with **62 passing groups/profiles**. Host timing
is simulated, not a measurement of ESP32 execution time. The independent DFT
oracle evaluates the reference formulas; it does not run the
Arduino sketch/framework or certify a physical sensor/flow calibration.

### Build matrix

Run in an exported ESP-IDF 5.5.6 shell:

```powershell
python tests/run_host_tests.py
$env:IDF_PY_BUILD_JOBS = "1"
python tests/build_matrix.py
```

The script creates separate ignored `sdkconfig.local.matrix-*` and
`build-matrix-*` paths. Fixtures `sdkconfig.ci` and
`tests/sdkconfig.enterprise-ci` contain only deliberately nonfunctional build
credentials. The real sdkconfig hash is checked before/after. Logs and result
JSON stay ignored. All profiles use esp32 / 8 MB flash and the existing 2 MB
factory application partition. No physical networking or sensing is claimed.
The executed matrix used two compiler jobs and an optional workspace-local
ccache (`build-cache/ccache`); the initial SPI build used one job. The command
above defaults to one job for machines with limited commit memory.

Final matrix exit code **0**, all seven profiles passed, with **zero compiler or
CMake warnings**. Each binary also passed ESP-IDF's application partition size
check. The build runner verified the actual generated target/auth/source symbols,
synthetic credential assignments, UART values and SPI/classification defaults.

| Profile | Application bytes | Hex | Fits 2 MB |
| --- | ---: | --- | --- |
| MOCK + Personal | 963120 | `0xeb230` | Yes |
| MOCK + Enterprise | 998112 | `0xf3ae0` | Yes |
| UART + Personal | 983600 | `0xf0230` | Yes |
| UART + Enterprise | 1018608 | `0xf8af0` | Yes |
| Single SPI + Personal | 1009632 | `0xf67e0` | Yes |
| Dual SPI + Personal | 1010400 | `0xf6ae0` | Yes |
| Dual SPI + Enterprise | 1045584 | `0xff450` | Yes |

ELF symbol inspection confirmed full Wi-Fi, SNTP and ThingsBoard TLS code in
every profile, including `esp_wifi_connect`, `esp_netif_sntp_init`,
`esp_crt_bundle_attach` and `esp_mqtt_client_enqueue`. Enterprise profiles include
PEAP setup/enterprise-enable APIs. SPI ELFs include the native driver, classifier,
KISS FFT and high-resolution timer; UART ELFs include the UART driver and the
shared pin guard. This checks linkage, not physical connectivity.

The final SPI builds' static DRAM data/BSS sizes are 42552 bytes (Personal,
single or dual) and 42712 bytes (dual Enterprise). IRAM sections are 106608 bytes
(single) and 106664 bytes (dual). Runtime allocations are additional, as below.
The actual local sdkconfig remained byte-for-byte unchanged. Generated configs,
ownership/hash records, binaries, logs and results remain ignored; no real
credentials or machine-specific paths were found in the 37 changed/new files.

### Runtime considerations and remaining hardware validation

The task uses priority 5, core 1 (core 0 on unicore) and a 6144-byte stack.
At default N=256, persistent sensor/classifier buffers need about 11 KB single
or 14 KB dual plus stack/TCB/driver/timer overhead; no PSRAM initialization is
required. N=1024 dual buffers need about 54 KB before the task stack. Every
window reuses all allocations. Status+XYZ wire time for two sensors is at least
144 us at 1 MHz, leaving 356 us of each 500 us period for driver/scheduling work.
This is a wire-time budget, not measured CPU utilization or guaranteed timing.
The final single-SPI Personal ELF contains 42552 bytes of `.dram0.data` plus
`.dram0.bss`, and 106608 bytes of IRAM vectors/text/end marker. These are linked
static sections, not total runtime RAM consumption; task stacks, Wi-Fi/TLS,
driver state and the sensor's persistent heap allocations are additional.
Diagnostics report actual acquisition/FFT durations, maximum lateness/pair-read
duration, stack high-water free bytes and free heap, outside acquisition.

Sampling rejects absolute lateness or interval jitter above one-quarter period,
including each sensor's read-completion intervals and drift from its first read,
coalesced/missing notifications, or read completion at/after the next deadline.
Read-completion times bound host latency, not the sensor's native sample phase.
Invalid windows are counted and never classified. Sensor faults retry without
rebooting; three consecutive bad-data windows reinitialize both devices after
a five-second delay. Timing faults skip windows without sensor-reset churn.
Confirmed observations wait through state-queue backpressure with their original
timestamps; nothing later overtakes them. No transitions can be observed while
sampling is suspended or hardware is unavailable, and pending RAM is not durable.

Still required on the physical Feather V2:

1. Verify supply integrity, WHO/readback, GPIO routing and CS/SCK timing on both
   devices, signed acceleration/orientation, sensor attachment and saturation.
2. Measure actual sample intervals, sequential sensor skew, max read/FFT time,
   CPU utilization, free heap and stack margin with continuous Wi-Fi/MQTT/TLS,
   Enterprise reconnects, SNTP, heartbeats and NVS writes/flash erases.
3. Check that enough complete windows meet the 125 us jitter/lateness limit at
   2 kHz. If not, improve acquisition scheduling/FIFO/filtering using measurements.
4. Measure below/inside/above-band excitation and aliasing; compare the mounted
   single/dual sensors against known water flow and external vibration.
5. Calibrate ON/OFF/confirmation/reference scale across temperature and flow
   rates; verify recovery, unplugged reference, queue saturation and network loss
   produce no fabricated states or discarded confirmed observations.
6. Verify offline event timestamps, reboot replay/PUBACK removal and heartbeats
   with the integrated task active. The pre-SNTP reboot limitation still applies.

Power improvements such as FIFO/interrupt batching, coordinated radio duty
cycling and sleep are future work; continuous sensing/networking remains active.

### Changed files and responsibilities

| Files | Responsibility |
| --- | --- |
| `main/sensor_accelerometer.c/.h` | Sensor task, timing, recovery, diagnostics, state submission |
| `main/iis3dwb.c/.h` | SPI2 driver, board SPI validation, sensor register/XYZ checks |
| `main/flow_classifier.c/.h` | Config validation, FFT power and hysteresis |
| `main/board_pins.c/.h`, `main/sensor_uart.c` | Shared package guard, unchanged UART protection/behavior |
| `main/CMakeLists.txt`, `main/Kconfig.projbuild` | Native driver/FFT compilation and mode-specific configuration |
| `third_party/kissfft/` | Pinned C FFT subset, provenance, copyright and BSD license |
| `tests/run_host_tests.py`, `tests/host/test_classifier.c`, `test_iis3dwb.c`, `test_accelerometer.c`, `test_pipeline.c` | New numerical, driver, task and real pipeline tests |
| `tests/host/include/driver/spi_master.h`, `driver/gpio.h`, `esp_system.h`, `esp_timer.h`, `esp_err.h`, `freertos/FreeRTOS.h`, `freertos/task.h`, `accelerometer_test_config.h` | Minimal deterministic hardware/RTOS fakes |
| `tests/build_matrix.py`, `tests/sdkconfig.accelerometer`, `tests/sdkconfig.accelerometer-dual`, `tests/sdkconfig.enterprise-ci` | Isolated reproducible seven-profile builds with fake credentials |
| `README.md`, `docs/validation.md` | Architecture, wiring, menuconfig, commands, sources and validation limits |

## Real-time acquisition overrun fix (December 1, 2026)

This follow-up responds to the user's real hardware report: both sensors and
networking initialize successfully, but the previous implementation rejected
approximately 13 windows/s at 1 MHz SPI or 11.8/s at 4 MHz with a 160 MHz CPU.
Communication errors remained zero. These observations are user-supplied;
**the new implementation has not been run/timed on physical hardware here**.
See [the complete timing investigation](acquisition-timing.md) for verified
defects versus hypotheses, timeout paths, metric definitions and exact next tests.

Changes are confined to acquisition, its necessary build/configuration support,
tests and documentation. The pre-fix uncommitted integration was preserved before
editing. Existing classifier math, sensor settings, pins, UART, Wi-Fi, SNTP,
MQTT/TLS, NVS/history, telemetry, battery and partitions remain unchanged. The
current real local sdkconfig (4 MHz SPI / 160 MHz CPU) is preserved byte-for-byte.
No flash, NVS erase, commit, push or history rewrite was performed.

### Verified defects and implementation changes

The old first-deadline epoch preceded IDF's actual timer epoch. A nonblocking
`esp_timer_stop()` could also race an already-running callback on CPU0, producing
a stale notification after CPU1's drain. Its generic timeout code combined several
failure modes, and detailed diagnostics depended on obtaining a valid window.
The supplied logs do not identify which defect/latency dominated on hardware.
Queued short SPI transfers and task-dispatched CPU0 timer notifications added
scheduling dependencies. Wi-Fi, task preemption, NVS/flash/cache delays and actual
SPI latency remain measurable hypotheses, rather than claimed hardware findings.

The new CPU1 priority-20 task registers a GPTimer level-2 ISR on its own core.
A 1 MHz free-running counter supplies absolute one-shot deadlines. The ISR
only captures metadata/notifies the task. Alarms are disarmed during FFT,
logging, recovery and backpressure; stale work is drained at window boundaries,
and unexpected active-window tokens are rejected. Late samples are never read
in catch-up bursts. Deadline/interval/phase validation retains its 125 us limit
at 2 kHz, with separate whole-window and notification wait timeouts.

Native polling SPI replaces queued interrupt transfers. The same six-byte XYZ
burst and fresh-data checks remain. Device reservations cover only that device's
status+XYZ pair and are released before changing chip selects, including errors.
Statistics distinguish actual SPI timeout/errors from measurement timing faults.
All averages/maxima, attempt/valid/invalid percentages and complete sample counts
are logged outside acquisition, including when every attempt fails.

New menuconfig settings are `FLOW_ACCEL_TASK_PRIORITY` (20, range 6–21) and
`FLOW_ACCEL_TIMING_DIAGNOSTICS` (enabled with diagnostics). SPI selection
automatically selects GPTimer cache-safe ISR/control placement in IRAM; ISR
context allocates internal RAM. FreeRTOS functions retain their default IRAM
placement. No CPU-frequency change is applied to the real configuration.

### Host tests

Before the timing changes: **62** host groups/profiles passed. After the changes:
**100** groups/profiles passed with `-std=c11 -Wall -Wextra -Werror`, exit **0**.

| Suite | Groups/profiles | Scope |
| --- | ---: | --- |
| Existing state/NVS/parser | 8 | Includes classifier through real state queue/NVS and timestamp-preserving backpressure |
| Existing MQTT | 4 | TLS/SNTP gates, reconnect, PUBACK, replay/outbox and heartbeat behavior |
| Existing UART GPIO | 4 | GPIO7/8, package/reserved/direction/overlap validation |
| Existing Wi-Fi auth | 8 | Personal and Enterprise modes, limits, credentials/cleanup |
| Existing classifier | 8 | Unchanged numerical DFT/FFT normalization, bands, XYZ, reference/hysteresis/invalid data |
| SPI driver | 4 | Polling protocol, signed XYZ, sensor faults, per-device reservation/release and transaction metrics |
| Pure acquisition timing | 4 | Deadline/tolerance/window edges, interval/phase drift, counters/percentages/frequency and reason classification |
| Actual clock/task/classifier | 60 | 20 each in single, dual and correction-disabled dual: startup, sensor/clock recovery, SPI timeouts, ISR gating, latency, missed/lost/stale work, window limits, read jitter, FFT gaps, initialization phase, fast notification, exact backpressure, metrics and 32-bit token wrap |

The fake clock also verifies that latency maxima include a delivered IRQ/task
wake beyond the full window budget, and that already-expired alarm arming is
counted separately. No production test hooks or copied scheduling implementation
replace the real task/clock functions. Tests do not simulate actual CPU load,
cache/flash stalls, interrupt nesting, RF, or real sensor signals.

### ESP-IDF build matrix

ESP-IDF 5.5.6 / esp32, 8 MB flash, existing 2 MB factory application partition.
Separate ignored local configs use only explicitly nonfunctional credentials.
The helper verifies generated auth/source/pin/rate/threshold/priority/timer flags
and CPU frequency, and hashes the real sdkconfig before/after. Builds use four
jobs and a workspace-local compiler cache on this machine; one job remains the
portable default for machines with limited commit memory.

```powershell
python tests/run_host_tests.py
python tests/build_matrix.py
```

Final matrix exit **0**: all **9** profiles passed, with **zero compiler or CMake
warnings**, no profile-setting mismatches and successful IDF partition-size checks.

| Profile | SPI / CPU MHz | Application bytes | Fits 2 MB |
| --- | --- | ---: | --- |
| MOCK + Personal | — / 160 | 963120 | Yes |
| MOCK + Enterprise | — / 160 | 998112 | Yes |
| UART + Personal | — / 160 | 983600 | Yes |
| UART + Enterprise | — / 160 | 1018608 | Yes |
| Single SPI + Personal | 1 / 160 | 1020256 | Yes |
| Dual SPI + Personal | 1 / 160 | 1022368 | Yes |
| Dual SPI + Enterprise | 1 / 160 | 1057552 | Yes |
| Dual SPI + Personal, 4 MHz comparison | 4 / 160 | 1022368 | Yes |
| Dual SPI + Personal, 240 MHz comparison | 4 / 240 | 1022368 | Yes |

ELF inspection confirms full Wi-Fi/SNTP/ThingsBoard TLS code in every profile,
Enterprise enable code where selected, and native GPTimer/polling/classification
functions in SPI images. The actual `alarm_fired` callback,
`xTaskGenericNotifyFromISR` and `gptimer_get_raw_count` symbols are in IRAM in
every SPI profile. Single-SPI static DRAM data/BSS is 42624 bytes, IRAM 110392;
dual Personal uses DRAM 42624 / IRAM 110448, and dual Enterprise uses DRAM
42792 / IRAM 110448. These figures exclude runtime heap, task stacks and driver
allocations. They do not measure CPU utilization or sampling jitter.

The real sdkconfig hash and all unrelated pre-existing main-module, portable
default and partition-file hashes match the pre-fix snapshot. All generated
build configurations, logs, binaries, ownership records and the pre-fix snapshot
remain ignored. No real credentials or machine-specific paths were added.

### Files changed by this follow-up

- `main/acquisition_clock.c/.h`: owner-core GPTimer and ISR-safe one-shot scheduling.
- `main/acquisition_timing.c/.h`: pure validation, reason categories and statistics.
- `main/sensor_accelerometer.c`: optimized acquisition, reporting, diagnostics and recovery.
- `main/iis3dwb.c/.h`: polling transfers, correct alternating-device reservations, SPI timing.
- `main/Kconfig.projbuild`, `main/CMakeLists.txt`: timing/priority controls and native GPTimer dependency.
- `tests/host/test_accelerometer.c`, `test_acquisition_timing.c`, `test_iis3dwb.c`:
  fault/timing/regression tests against the actual C implementations.
- `tests/host/include/driver/gptimer.h`, `driver/spi_master.h`, `esp_attr.h`,
  `esp_heap_caps.h`, `freertos/task.h`, `freertos/FreeRTOS.h`,
  `accelerometer_test_config.h`: focused hardware/RTOS fakes.
- `tests/run_host_tests.py`, `tests/build_matrix.py`, `tests/sdkconfig.spi-4mhz`,
  `tests/sdkconfig.cpu240`: extended test/build profiles.
- `README.md`, `docs/acquisition-timing.md`, `docs/validation.md`: current design,
  findings, diagnostic interpretation, limitations and manual hardware commands.

Physical validation must still establish that valid windows are sustained while
Wi-Fi/MQTT, NVS writes/replay and heartbeats run, and quantify invalid-window
frequency, timing distribution, stack/heap margin and CPU utilization. The next
comparison starts at the user's working 4 MHz SPI / 160 MHz CPU, then optionally
compares 240 MHz without changing the algorithm. The native-ODR aliasing and
sequential-sensor limitations remain. FIFO/filtering/resampling is documented as
a separate next design if software-timed acquisition is still insufficient;
it has not silently replaced the requested 2 kHz algorithm.
