# ESP32 Transition Plan (nRF52840 Feather -> NodeMCU-32S)

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Port the firmware from the Adafruit Feather nRF52840 to a NodeMCU-32S v1.1 (ESP32-WROOM-32) so all four phases run with the same sensors, DSP and telemetry, and prove it with host and on-board tests.

**Architecture:** Only the hardware-specific layer changes. The HAL swaps the nRF TIMER3 + GPIOTE/PPI hardware capture for a GPIO interrupt that reads the 1 µs `esp_timer` as its first instruction, pinned to core 1 while Bluetooth runs on core 0. Bluefruit is replaced by NimBLE-Arduino with the same GATT services, and the FreeRTOS tasks move to ESP32 conventions (pinned to core 1, stack sizes in bytes, spinlock critical sections). Drivers, DSP, buffering, protocol and the 53 host tests do not change.

**Tech Stack:** PlatformIO, `espressif32@6.9.0` (Arduino-ESP32 2.0.17 / ESP-IDF 4.4), board `nodemcu-32s`, `h2zero/NimBLE-Arduino@~1.4.3`, Unity (host + on-board tests).

## Global Constraints

- Target: NodeMCU-32S v1.1, ESP32-WROOM-32, CP2102 USB-serial, Linux port `/dev/ttyUSB0`.
- ESP32 only. All nRF52840 code, envs, the Feather/BT840 board sections, `boards/bt840.json` and `variants/bt840/` are removed.
- `SERIAL_BAUD` stays **115200** (user decision). The raw CSV stream uses about 67 % of it; do not add extra per-sample output.
- Interrupt timestamps: `esp_timer_get_time()` read first thing in an `IRAM_ATTR` GPIO ISR (option 1). No MCPWM capture.
- Timestamps stay `uint32_t` microseconds (wrap every ~71.6 min), compared with unsigned subtraction only.
- BLE stays on with the same services and UUIDs: HRS 0x180D (0x2A37, 0x2A38), PLX 0x1822 (0x2A5F, 0x2A60), custom `4f9a0001-7c1e-4b6d-9a2f-3e8c5d1b7a60` with `...0002` beat, `...0003` status, `...0004` raw. ESP32 is BLE 4.2: no 2M PHY.
- Acquisition ISR, acquisition task and DSP task run on core 1 (`APP_CORE 1`). Bluetooth stays on core 0.
- Do not modify `lib/dsp`, `lib/drivers` logic, `lib/protocol` encoders or the existing host tests. Existing uncommitted user edits (comments in `max30102.cpp`, `app_config.h`, `SummaryForFriday.md`, `.gitignore`) must be preserved.
- Personal notes (`notes.txt`, `FridayPlans.txt`, `SummaryForFriday.md`) are not edited by this plan.

---

## Design Summary (approved)

| Area | nRF52840 (old) | ESP32 (new) |
|---|---|---|
| Timebase | TIMER3 at 1 MHz | low 32 bits of `esp_timer_get_time()` (1 µs, 64-bit) |
| Edge timestamp | GPIOTE event -> PPI -> TIMER capture (hardware latch) | GPIO ISR in IRAM reads the timer first, on core 1 (expected 2-5 µs latency, measured by a loopback test) |
| BLE | Bluefruit / S140 SoftDevice | NimBLE-Arduino 1.4 |
| USB serial | TinyUSB CDC (native USB) | CP2102 UART bridge at 115200 baud |
| Tasks | `xTaskCreate`, `TASK_PRIO_HIGH/NORMAL`, stack in words | `xTaskCreatePinnedToCore(..., APP_CORE)`, priorities 5 (acq) / 3 (dsp) / 1 (loop), stack in bytes |
| Critical sections | `taskENTER_CRITICAL()` | `portENTER_CRITICAL(&mux)` / `portENTER_CRITICAL_ISR(&mux)` |
| Ring buffer fence | ARM `dmb` | `__atomic_thread_fence` (GCC emits `memw` on Xtensa) |
| I2C chunk | 30 bytes (64-byte Wire buffer) | 96 bytes (128-byte Wire buffer, multiple of 6) |

Why option 1 is enough: ECG samples are 3.9 ms apart, PPG 10 ms, and `timestamp_recon` smooths edge times with an EMA. A few µs of ISR jitter is invisible next to PAT values of 100-300 ms. Pinning the ISR to core 1 keeps the radio (core 0) from delaying it, which is what PPI protected against on the nRF.

### Pin map (NodeMCU-32S)

| Signal | ESP32 GPIO | Board label | Connects to |
|---|---|---|---|
| ECG SCK | 18 | D18 | MAX30003WING SCLK |
| ECG MOSI | 23 | D23 | MAX30003WING SDI (MOSI) |
| ECG MISO | 19 | D19 | MAX30003WING SDO (MISO) |
| ECG CS | 5 | D5 | MAX30003WING CSB |
| ECG INTB | 26 | D26 | MAX30003WING INTB |
| PPG SDA | 21 | D21 | MAX30102 SDA |
| PPG SCL | 22 | D22 | MAX30102 SCL |
| PPG INT | 27 | D27 | MAX30102 INT |
| Status LED | 2 | onboard blue LED | nothing (on the board) |
| Test drive | 25 | D25 | jumper to GPIO 33 (on-board tests only) |
| Test sense | 33 | D33 | jumper to GPIO 25 (on-board tests only) |
| 3.3 V | 3V3 | 3V3 | VIN/3V3 of both sensor boards |
| Ground | GND | GND | GND of both sensor boards |

All these pins exist on both the 30-pin and 38-pin NodeMCU-32S layouts. GPIO 34-39 are avoided (input only, no pull-ups). GPIO 5 and 2 are boot-strapping pins but safe here: CS idles high, the LED does not hold GPIO 2 high at reset.

### Tests that prove the port

| Test | Where | Proves | Needs |
|---|---|---|---|
| 53 existing host tests | `pio test -e native` | DSP, buffering, protocol unchanged | PC only |
| `test_hw_timebase` | `pio test -e esp32_test -f test_hw_timebase` | timestamp is monotonic, 1 MHz (vs CPU cycle counter, 0.1 %), equals `esp_timer` | board |
| `test_hw_irq_loopback` | `-f test_hw_irq_loopback` | 1000 edges, 0 missed, timestamp never before the edge, avg < 20 µs, max < 50 µs, also while BLE advertises | board + jumper 25-33 |
| `test_hw_ring_buffer_cross_core` | `-f test_hw_ring_buffer_cross_core` | 500 000 samples core 0 -> core 1, 0 lost, 0 reordered, 0 torn | board |
| `test_hw_ble` | `-f test_hw_ble` | NimBLE starts, all services/characteristics exist, advertising, publishing without a central is safe | board |
| `test_hw_sensors` | `-f test_hw_sensors` | PART_ID 0x15, INFO valid, config read-back, 4 s of interrupt acquisition at 256 Hz ±2 % and 100 Hz ±5 % with 0 overflows, 0 gaps, ≤ 2 polled reads | board + sensors wired |
| Build | `pio run -e esp32_phase1 ... -e esp32` | all four phases compile | PC only |
| Manual acceptance | Task 7 | Phases 1-4 on real hardware, BLE in nRF Connect | board + sensors + phone |

---

## File Structure

| File | Action | Responsibility |
|---|---|---|
| `platformio.ini` | Rewrite | ESP32 envs `esp32_phase1..3`, `esp32` (Phase 4), `esp32_test`, `native` |
| `include/board_config.h` | Rewrite | NodeMCU-32S pins, buses, I2C chunk, core/priority assignment |
| `include/app_config.h` | Modify (2 comments) | `SERIAL_BAUD` and `BLE_RAW_STREAM_ENABLE` comments |
| `boards/bt840.json`, `variants/bt840/*` | Delete | nRF custom board |
| `lib/hal/hal_timestamp.{h,cpp}` | Rewrite | `esp_timer` timebase |
| `lib/hal/hal_irq.{h,cpp}` | Rewrite | IRAM GPIO ISR trampolines that timestamp first |
| `lib/hal/hal_spi.{h,cpp}` | Modify | ESP32 `SPI.begin(sck, miso, mosi)`, `transferBytes` |
| `lib/hal/hal_i2c.cpp` | Modify | `Wire.begin(sda, scl, hz)` |
| `lib/buffering/ring_buffer.c` | Modify | single portable fence |
| `lib/telemetry/ble_sink.{h,cpp}` | Rewrite | NimBLE GATT server |
| `lib/protocol/ble_payload.h` | Modify (1 comment) | "Bluefruit" -> "NimBLE" |
| `lib/app/acq_task.cpp` | Modify | IRAM callbacks, spinlock, pinned task, new attach API |
| `lib/app/dsp_task.cpp` | Modify | pinned task, stack in bytes |
| `lib/app/phase1.cpp`, `phase3.cpp`, `phase4.cpp` | Modify | messages/comments that mention nRF pins, GPIOTE, PPI, SoftDevice |
| `test/test_hw_*/test_main.cpp` | Create (5 suites) | on-board tests |
| `tools/serial_logger.py`, `tools/plot_serial.py` | Modify (docstrings) | `/dev/ttyUSB0` examples |
| `README.md`, `FIRMWARE_PLAN.md` | Modify | ESP32 hardware, envs, wiring, flashing |

---

### Task 0: Preparation

**Files:** none changed.

- [ ] **Step 1: Ask the user before committing their pending edits**, then commit them on their own so the port diff stays clean:

```bash
cd /home/juancho/Desktop/F26/SD1/Benchtop_code
git add .gitignore SummaryForFriday.md include/app_config.h lib/drivers/max30102/max30102.cpp
git commit -m "docs: comment app_config defines and max30102 configure"
```

- [ ] **Step 2: Create the work branch**

```bash
git checkout -b esp32-port
```

- [ ] **Step 3: Install the ESP32 platform**

Run: `pio pkg install -g -p "espressif32@6.9.0"`
Expected: `Platform Manager: espressif32@6.9.0 has been installed!`

- [ ] **Step 4: Check serial access for the CP2102**

Run: `groups | tr ' ' '\n' | grep -x dialout; ls /dev/ttyUSB*`
Expected: `dialout` and `/dev/ttyUSB0` (board plugged in). If `dialout` is missing: `sudo usermod -aG dialout $USER`, then log out and back in.

- [ ] **Step 5: Baseline host tests**

Run: `pio test -e native`
Expected: `53 test cases: 53 succeeded`.

---

### Task 1: Build system and board configuration

**Files:**
- Rewrite: `platformio.ini`
- Rewrite: `include/board_config.h`
- Delete: `boards/bt840.json`, `variants/bt840/variant.h`, `variants/bt840/variant.cpp`
- Modify: `include/app_config.h` (two comments)

**Interfaces:**
- Produces: macros `BOARD_NODEMCU_32S`, `BOARD_NAME`, `PIN_ECG_CS`, `PIN_ECG_INTB`, `PIN_PPG_INT`, `PIN_ECG_SCK`, `PIN_ECG_MOSI`, `PIN_ECG_MISO`, `PIN_PPG_SDA`, `PIN_PPG_SCL`, `PIN_STATUS_LED`, `STATUS_LED_ON_LEVEL`, `PIN_TEST_DRIVE`, `PIN_TEST_SENSE`, `ECG_SPI_PORT`, `ECG_SPI_HZ`, `PPG_I2C_PORT`, `PPG_I2C_HZ`, `PPG_I2C_ADDR`, `I2C_MAX_CHUNK_BYTES`, `APP_CORE`, `TASK_PRIO_ACQ`, `TASK_PRIO_DSP`. Removed: `NRF_PIN`, `TS_TIMER`, `TS_CC_*`, `TS_PPI_CH_*`.

- [ ] **Step 1: Replace `platformio.ini`**

```ini
; Ring cardiovascular monitor firmware (MAX30003 ECG + MAX30102 PPG on an ESP32 NodeMCU-32S).
;
;   pio run -e esp32_phase1 -t upload    Phase 1: bus and silicon sanity check
;   pio run -e esp32_phase2 -t upload    Phase 2: register config + polling CSV
;   pio run -e esp32_phase3 -t upload    Phase 3: timestamped interrupts + ring buffers
;   pio run -e esp32 -t upload           Phase 4: full DSP + serial/BLE telemetry
;   pio test -e esp32_test               On-board tests (test/test_hw_*, see README)
;   pio test -e native                   Host unit tests (buffering + DSP)

[platformio]
default_envs = esp32

[esp32_common]
platform = espressif32@6.9.0
board = nodemcu-32s
framework = arduino
monitor_speed = 115200
monitor_filters = esp32_exception_decoder
lib_ldf_mode = deep+
lib_deps =
    h2zero/NimBLE-Arduino@~1.4.3
build_flags =
    -I include
    -Wall
    -Wno-unused-parameter
    -DBOARD_NODEMCU_32S

[env:esp32_phase1]
extends = esp32_common
build_flags = ${esp32_common.build_flags} -DFW_PHASE=1

[env:esp32_phase2]
extends = esp32_common
build_flags = ${esp32_common.build_flags} -DFW_PHASE=2

[env:esp32_phase3]
extends = esp32_common
build_flags = ${esp32_common.build_flags} -DFW_PHASE=3

[env:esp32]
extends = esp32_common
build_flags = ${esp32_common.build_flags} -DFW_PHASE=4

[env:esp32_test]
extends = esp32_common
test_framework = unity
test_filter = test_hw_*
test_build_src = no

[env:native]
platform = native
test_framework = unity
test_build_src = no
test_ignore = test_hw_*
lib_ignore = hal, drivers, telemetry, app
build_flags =
    -I include
    -Wall
    -pthread
    -lm
    -DUNITY_INCLUDE_DOUBLE
```

- [ ] **Step 2: Replace `include/board_config.h`**

```c
#pragma once

// Single source of truth for every GPIO, bus, and task assignment. Pin values
// are raw ESP32 GPIO numbers (the "Dxx"/"GPIOxx" labels on the NodeMCU-32S).

#if defined(BOARD_NODEMCU_32S)

  #define BOARD_NAME            "NodeMCU-32S (ESP32-WROOM-32)"

  #define PIN_ECG_CS            5     // VSPI CS   | Chip Select for the MAX30003 (strap pin, idles high)
  #define PIN_ECG_INTB          26    // Interrupt for the MAX30003 (open-drain, internal pull-up)
  #define PIN_PPG_INT           27    // Interrupt for the MAX30102 (open-drain, internal pull-up)

  #define PIN_ECG_SCK           18    // VSPI SCK  | Serial Clock for the MAX30003
  #define PIN_ECG_MOSI          23    // VSPI MOSI | Serial Master Out Slave In for the MAX30003
  #define PIN_ECG_MISO          19    // VSPI MISO | Serial Master In Slave Out for the MAX30003

  #define PIN_PPG_SDA           21    // Serial Data for the MAX30102
  #define PIN_PPG_SCL           22    // Serial Clock for the MAX30102

  #define PIN_STATUS_LED        2     // Onboard blue LED
  #define STATUS_LED_ON_LEVEL   HIGH  // HIGH means the LED is on when the pin is HIGH

  // On-board tests only (test_hw_irq_loopback): jumper GPIO 25 to GPIO 33.
  #define PIN_TEST_DRIVE        25
  #define PIN_TEST_SENSE        33

#else
  #error "Define BOARD_NODEMCU_32S (see platformio.ini)"
#endif

// ---- Buses ---------------------------------------------------------------
#define ECG_SPI_PORT            SPI         // VSPI on the ESP32
#define ECG_SPI_HZ              4000000UL   // MAX30003: SPI mode 0, max 12 MHz

#define PPG_I2C_PORT            Wire
#define PPG_I2C_HZ              400000UL
#define PPG_I2C_ADDR            0x57  // Default address for the MAX30102

// Wire RX buffer is 128 bytes on the ESP32; chunks must also be a multiple of
// the 6-byte MAX30102 Red+IR sample so no transaction ends mid-sample.
#define I2C_MAX_CHUNK_BYTES     96

// ---- Tasks ---------------------------------------------------------------
// Bluetooth runs on core 0. The edge ISRs and the acquisition/DSP tasks run on
// core 1 so radio work never delays an interrupt timestamp. Arduino loop()
// runs on core 1 at priority 1.
#define APP_CORE                1
#define TASK_PRIO_ACQ           5
#define TASK_PRIO_DSP           3
```

- [ ] **Step 3: Update two comments in `include/app_config.h`**

Replace:
```c
// USB serial baud rate (USB CDC ignores it, but keep monitor settings consistent).
```
with:
```c
// Baud rate of the CP2102 USB-serial link; the monitor and logger must match.
```

Replace:
```c
// 1 = also stream raw waveforms over BLE (needs a large MTU and the 2M PHY).
#define BLE_RAW_STREAM_ENABLE     0       // requests 247-byte MTU + 2M PHY on connect
```
with:
```c
// 1 = also stream raw waveforms over BLE (needs a large MTU; ESP32 is BLE 4.2, 1M PHY only).
#define BLE_RAW_STREAM_ENABLE     0       // requests a 247-byte MTU on connect
```

- [ ] **Step 4: Delete the nRF custom board files**

```bash
git rm boards/bt840.json variants/bt840/variant.h variants/bt840/variant.cpp
```

- [ ] **Step 5: Verify host tests still pass and ESP32 build fails only in nRF code**

Run: `pio test -e native`
Expected: `53 test cases: 53 succeeded` (no `test_hw_*` suites listed).

Run: `pio run -e esp32_phase1 2>&1 | grep -E "error" | head`
Expected: FAIL with errors only in `lib/hal/hal_timestamp.cpp`, `lib/hal/hal_irq.cpp`, `lib/hal/hal_spi.cpp` (`setPins`), `lib/telemetry/ble_sink.cpp` (`bluefruit.h`) or `lib/app/*` (`TASK_PRIO_*`, `TS_*`). These are fixed in Tasks 2-5.

- [ ] **Step 6: Commit**

```bash
git add platformio.ini include/board_config.h include/app_config.h
git commit -m "build: switch to espressif32 NodeMCU-32S envs and pin map"
```

---

### Task 2: HAL port (timebase, timestamped IRQ, SPI, I2C) with on-board tests

**Files:**
- Create: `test/test_hw_timebase/test_main.cpp`
- Create: `test/test_hw_irq_loopback/test_main.cpp`
- Rewrite: `lib/hal/hal_timestamp.h`, `lib/hal/hal_timestamp.cpp`
- Rewrite: `lib/hal/hal_irq.h`, `lib/hal/hal_irq.cpp`
- Modify: `lib/hal/hal_spi.h`, `lib/hal/hal_spi.cpp`, `lib/hal/hal_i2c.cpp`

**Interfaces:**
- Consumes: `PIN_TEST_DRIVE`, `PIN_TEST_SENSE`, SPI/I2C pin macros from Task 1.
- Produces:
  - `void hal_timestamp_init(void);`
  - `uint32_t hal_timestamp_now_us(void);` (task and ISR safe)
  - `typedef void (*hal_irq_edge_cb_t)(uint32_t t_edge_us);`
  - `bool hal_irq_attach_timestamped(uint8_t slot, uint8_t pin, hal_irq_edge_cb_t cb);` (cb must be `IRAM_ATTR`)
  - `void hal_irq_detach(uint8_t pin);`
  - `bool hal_irq_pin_is_low(uint8_t pin);`
  - SPI/I2C function signatures unchanged.

- [ ] **Step 1: Write the timebase test** `test/test_hw_timebase/test_main.cpp`

```cpp
#include <Arduino.h>
#include <esp_timer.h>
#include <unity.h>

#include "hal_timestamp.h"

void setUp(void) {}
void tearDown(void) {}

static void test_now_matches_esp_timer(void)
{
  const uint32_t a = hal_timestamp_now_us();
  const uint32_t b = (uint32_t)esp_timer_get_time();
  TEST_ASSERT_UINT32_WITHIN(5, 0, b - a);
}

static void test_now_never_goes_backwards(void)
{
  uint32_t prev = hal_timestamp_now_us();
  uint32_t backwards = 0;
  for (int i = 0; i < 200000; i++) {
    const uint32_t t = hal_timestamp_now_us();
    if ((int32_t)(t - prev) < 0) {
      backwards++;
    }
    prev = t;
  }
  TEST_ASSERT_EQUAL_UINT32(0, backwards);
}

// The CPU cycle counter is an independent counter; over 1 s the two must agree
// to 0.1 %. CCOUNT wraps after 2^32 cycles (17.9 s at 240 MHz).
static void test_rate_is_1mhz_against_cpu_cycles(void)
{
  const uint32_t mhz = getCpuFrequencyMhz();
  const uint32_t c0 = ESP.getCycleCount();
  const uint32_t t0 = hal_timestamp_now_us();
  delay(1000);
  const uint32_t c1 = ESP.getCycleCount();
  const uint32_t t1 = hal_timestamp_now_us();
  const float cycles_us = (float)(c1 - c0) / (float)mhz;
  const float ts_us = (float)(t1 - t0);
  TEST_ASSERT_FLOAT_WITHIN(cycles_us * 0.001f, cycles_us, ts_us);
}

void setup()
{
  delay(2000);  // let the serial monitor attach
  hal_timestamp_init();
  UNITY_BEGIN();
  RUN_TEST(test_now_matches_esp_timer);
  RUN_TEST(test_now_never_goes_backwards);
  RUN_TEST(test_rate_is_1mhz_against_cpu_cycles);
  UNITY_END();
}

void loop() {}
```

- [ ] **Step 2: Write the loopback test** `test/test_hw_irq_loopback/test_main.cpp`

```cpp
// Needs a jumper wire from GPIO 25 (PIN_TEST_DRIVE) to GPIO 33 (PIN_TEST_SENSE).
#include <Arduino.h>
#include <unity.h>

#include "board_config.h"
#include "hal_irq.h"
#include "hal_timestamp.h"

namespace {

constexpr int kEdges = 1000;
constexpr uint32_t kEdgeTimeoutUs = 1000;
constexpr uint32_t kMaxAvgLatencyUs = 20;
constexpr uint32_t kMaxLatencyUs = 50;

volatile uint32_t g_edge_t = 0;
volatile uint32_t g_edge_count = 0;

void IRAM_ATTR on_edge(uint32_t t_edge_us)
{
  g_edge_t = t_edge_us;
  g_edge_count = g_edge_count + 1;
}

struct LatencyResult {
  uint32_t missed;
  uint32_t avg_us;
  uint32_t max_us;
  int32_t min_us;
};

// Drive the jumper low kEdges times. t0 is read just before the write, so
// latency = ISR timestamp - t0 includes the digitalWrite itself.
LatencyResult measure_edges()
{
  LatencyResult r = {0, 0, 0, INT32_MAX};
  uint64_t sum = 0;
  uint32_t seen = 0;
  for (int i = 0; i < kEdges; i++) {
    digitalWrite(PIN_TEST_DRIVE, HIGH);
    delayMicroseconds(200);
    const uint32_t before = g_edge_count;
    const uint32_t t0 = hal_timestamp_now_us();
    digitalWrite(PIN_TEST_DRIVE, LOW);
    while (g_edge_count == before && hal_timestamp_now_us() - t0 < kEdgeTimeoutUs) {
    }
    if (g_edge_count == before) {
      r.missed++;
      continue;
    }
    const int32_t lat = (int32_t)(g_edge_t - t0);
    if (lat < r.min_us) {
      r.min_us = lat;
    }
    if (lat > 0 && (uint32_t)lat > r.max_us) {
      r.max_us = (uint32_t)lat;
    }
    sum += (uint32_t)(lat > 0 ? lat : 0);
    seen++;
    delayMicroseconds(200);
  }
  r.avg_us = seen ? (uint32_t)(sum / seen) : 0;
  return r;
}

void check_latency(const LatencyResult &r)
{
  TEST_ASSERT_EQUAL_UINT32_MESSAGE(0, r.missed, "edges missed");
  TEST_ASSERT_TRUE_MESSAGE(r.min_us >= 0, "timestamp earlier than the edge");
  TEST_ASSERT_LESS_THAN_UINT32(kMaxAvgLatencyUs, r.avg_us);
  TEST_ASSERT_LESS_THAN_UINT32(kMaxLatencyUs, r.max_us);
}

}  // namespace

void setUp(void)
{
  pinMode(PIN_TEST_DRIVE, OUTPUT);
  digitalWrite(PIN_TEST_DRIVE, HIGH);
  delay(2);
}

void tearDown(void)
{
  hal_irq_detach(PIN_TEST_SENSE);
}

static void test_attach_rejects_bad_arguments(void)
{
  TEST_ASSERT_FALSE(hal_irq_attach_timestamped(HAL_IRQ_MAX_SLOTS, PIN_TEST_SENSE, on_edge));
  TEST_ASSERT_FALSE(hal_irq_attach_timestamped(0, PIN_TEST_SENSE, nullptr));
}

static void test_jumper_is_present(void)
{
  TEST_ASSERT_TRUE(hal_irq_attach_timestamped(0, PIN_TEST_SENSE, on_edge));
  digitalWrite(PIN_TEST_DRIVE, LOW);
  delayMicroseconds(50);
  TEST_ASSERT_TRUE_MESSAGE(hal_irq_pin_is_low(PIN_TEST_SENSE), "jumper GPIO25-GPIO33 missing");
  digitalWrite(PIN_TEST_DRIVE, HIGH);
  delayMicroseconds(50);
  TEST_ASSERT_FALSE(hal_irq_pin_is_low(PIN_TEST_SENSE));
}

static void test_no_edges_while_line_idles_high(void)
{
  TEST_ASSERT_TRUE(hal_irq_attach_timestamped(0, PIN_TEST_SENSE, on_edge));
  const uint32_t before = g_edge_count;
  delay(100);
  TEST_ASSERT_EQUAL_UINT32(before, g_edge_count);
}

static void test_edges_timestamped_idle(void)
{
  TEST_ASSERT_TRUE(hal_irq_attach_timestamped(0, PIN_TEST_SENSE, on_edge));
  const LatencyResult r = measure_edges();
  printf("idle: avg %lu us, max %lu us, missed %lu\n", (unsigned long)r.avg_us,
         (unsigned long)r.max_us, (unsigned long)r.missed);
  check_latency(r);
}

void setup()
{
  delay(2000);
  hal_timestamp_init();
  UNITY_BEGIN();
  RUN_TEST(test_attach_rejects_bad_arguments);
  RUN_TEST(test_jumper_is_present);
  RUN_TEST(test_no_edges_while_line_idles_high);
  RUN_TEST(test_edges_timestamped_idle);
  UNITY_END();
}

void loop() {}
```

- [ ] **Step 3: Run the tests to verify they fail**

Run: `pio test -e esp32_test -f test_hw_timebase`
Expected: FAIL to compile (`nrf_sdm.h: No such file or directory` in `hal_timestamp.cpp`).

- [ ] **Step 4: Replace `lib/hal/hal_timestamp.h`**

```c
#pragma once

#include <stdint.h>

// Free-running 32-bit, 1 MHz timebase: the low 32 bits of esp_timer_get_time().
// Wraps every ~71.6 min; compare timestamps with unsigned subtraction only.

// esp_timer starts at boot; kept so callers do not depend on the timer source.
void hal_timestamp_init(void);

// Current time. Safe from tasks and ISRs (lives in IRAM).
uint32_t hal_timestamp_now_us(void);
```

- [ ] **Step 5: Replace `lib/hal/hal_timestamp.cpp`**

```cpp
#include "hal_timestamp.h"

#include <Arduino.h>
#include <esp_timer.h>

void hal_timestamp_init(void) {}

uint32_t IRAM_ATTR hal_timestamp_now_us(void)
{
  return (uint32_t)esp_timer_get_time();
}
```

- [ ] **Step 6: Replace `lib/hal/hal_irq.h`**

```c
#pragma once

#include <stdint.h>

// Falling-edge interrupts with timestamps. The ISR reads hal_timestamp_now_us()
// as its first action, then calls the callback with that time. The GPIO ISR is
// installed on the core that first calls attach (core 1 from setup()), away
// from the Bluetooth stack on core 0. Callbacks run in ISR context: they must
// be IRAM_ATTR and may only use FreeRTOS FromISR calls.

typedef void (*hal_irq_edge_cb_t)(uint32_t t_edge_us);

#define HAL_IRQ_MAX_SLOTS 2

// slot: 0..HAL_IRQ_MAX_SLOTS-1, one per interrupt line. Enables the pin's
// internal pull-up (INTB/INT are open-drain).
bool hal_irq_attach_timestamped(uint8_t slot, uint8_t pin, hal_irq_edge_cb_t cb);

void hal_irq_detach(uint8_t pin);

bool hal_irq_pin_is_low(uint8_t pin);
```

- [ ] **Step 7: Replace `lib/hal/hal_irq.cpp`**

```cpp
#include "hal_irq.h"

#include <Arduino.h>

#include "hal_timestamp.h"

namespace {

hal_irq_edge_cb_t g_cbs[HAL_IRQ_MAX_SLOTS];

void IRAM_ATTR trampoline0() { g_cbs[0](hal_timestamp_now_us()); }
void IRAM_ATTR trampoline1() { g_cbs[1](hal_timestamp_now_us()); }

const voidFuncPtr kTrampolines[HAL_IRQ_MAX_SLOTS] = {trampoline0, trampoline1};

}  // namespace

bool hal_irq_attach_timestamped(uint8_t slot, uint8_t pin, hal_irq_edge_cb_t cb)
{
  if (slot >= HAL_IRQ_MAX_SLOTS || cb == nullptr ||
      digitalPinToInterrupt(pin) == NOT_AN_INTERRUPT) {
    return false;
  }
  g_cbs[slot] = cb;
  pinMode(pin, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(pin), kTrampolines[slot], FALLING);
  return true;
}

void hal_irq_detach(uint8_t pin)
{
  detachInterrupt(digitalPinToInterrupt(pin));
}

bool hal_irq_pin_is_low(uint8_t pin)
{
  return digitalRead(pin) == LOW;
}
```

- [ ] **Step 8: Port `lib/hal/hal_spi.cpp`** (ESP32 `SPIClass` has no `setPins` and no 3-argument `transfer`)

Replace `hal_spi_init` body and `hal_spi_transfer`:

```cpp
void hal_spi_init(void)
{
  pinMode(PIN_ECG_CS, OUTPUT);
  digitalWrite(PIN_ECG_CS, HIGH);

  // CS is driven manually (-1), so a command and its burst share one CS window.
  ECG_SPI_PORT.begin(PIN_ECG_SCK, PIN_ECG_MISO, PIN_ECG_MOSI, -1);
}
```

```cpp
void hal_spi_transfer(const uint8_t *tx, uint8_t *rx, size_t len)
{
  static const uint8_t kZeros[32] = {0};
  while (len > 0) {
    const size_t n = len < sizeof(kZeros) ? len : sizeof(kZeros);
    ECG_SPI_PORT.transferBytes(tx ? tx : kZeros, rx, (uint32_t)n);
    if (tx) {
      tx += n;
    }
    if (rx) {
      rx += n;
    }
    len -= n;
  }
}
```

In `lib/hal/hal_spi.h` replace the last comment:
```c
// Full-duplex EasyDMA transfer while selected. Buffers must be in RAM, not
// flash. tx may be NULL (clocks out the over-read character); rx may be NULL.
```
with:
```c
// Full-duplex transfer while selected. tx may be NULL (clocks out zeros);
// rx may be NULL.
```

- [ ] **Step 9: Port `lib/hal/hal_i2c.cpp` `hal_i2c_init`**

```cpp
void hal_i2c_init(void)
{
  PPG_I2C_PORT.begin(PIN_PPG_SDA, PIN_PPG_SCL, PPG_I2C_HZ);
}
```

- [ ] **Step 10: Run the tests to verify they pass** (board on USB, jumper 25-33 in place)

Run: `pio test -e esp32_test -f test_hw_timebase`
Expected: `3 Tests 0 Failures 0 Ignored`, `PASSED`.

Run: `pio test -e esp32_test -f test_hw_irq_loopback`
Expected: `4 Tests 0 Failures 0 Ignored`, `PASSED`, and an `idle: avg N us, max M us, missed 0` line with N < 20 and M < 50. Record N and M in the commit message.

- [ ] **Step 11: Commit**

```bash
git add lib/hal test/test_hw_timebase test/test_hw_irq_loopback
git commit -m "hal: esp_timer timebase and IRAM timestamped GPIO interrupts (idle avg N us, max M us)"
```

---

### Task 3: Ring buffer fence + cross-core test

**Files:**
- Create: `test/test_hw_ring_buffer_cross_core/test_main.cpp`
- Modify: `lib/buffering/ring_buffer.c:5-11`

**Interfaces:**
- Consumes: `rb_init`, `rb_push`, `rb_pop`, `rb_count`, `rb_overflows` (unchanged).

- [ ] **Step 1: Write the test** `test/test_hw_ring_buffer_cross_core/test_main.cpp`

```cpp
// Producer on core 0, consumer on core 1, through the same SPSC ring buffer the
// acquisition and DSP tasks use. Catches a missing memory fence as lost,
// reordered or torn samples.
#include <Arduino.h>
#include <unity.h>

#include "ring_buffer.h"

namespace {

constexpr uint32_t kCapacity = 256;  // small so the indices wrap many times
constexpr uint32_t kItems = 500000;
constexpr uint32_t kTimeoutMs = 10000;

sample_t g_storage[kCapacity];
ring_buffer_t g_rb;

int32_t pattern(uint32_t i) { return (int32_t)(i * 2654435761u); }

void producer(void *)
{
  for (uint32_t i = 0; i < kItems; i++) {
    while (rb_count(&g_rb) >= kCapacity) {
    }
    const sample_t s = {i, pattern(i)};
    rb_push(&g_rb, &s);
  }
  vTaskDelete(nullptr);
}

}  // namespace

void setUp(void) {}
void tearDown(void) {}

static void test_cross_core_transfer_is_lossless_and_ordered(void)
{
  TEST_ASSERT_TRUE(rb_init(&g_rb, g_storage, kCapacity));
  TEST_ASSERT_EQUAL(pdPASS, xTaskCreatePinnedToCore(producer, "prod", 4096, nullptr, 1,
                                                     nullptr, 0));
  uint32_t expected = 0;
  uint32_t bad = 0;
  const uint32_t start = millis();
  while (expected < kItems && millis() - start < kTimeoutMs) {
    sample_t s;
    if (rb_pop(&g_rb, &s)) {
      if (s.timestamp_us != expected || s.raw_sample != pattern(expected)) {
        bad++;
      }
      expected++;
    }
  }
  printf("transferred %lu samples in %lu ms\n", (unsigned long)expected,
         (unsigned long)(millis() - start));
  TEST_ASSERT_EQUAL_UINT32(kItems, expected);
  TEST_ASSERT_EQUAL_UINT32(0, bad);
  TEST_ASSERT_EQUAL_UINT32(0, rb_overflows(&g_rb));
}

void setup()
{
  delay(2000);
  UNITY_BEGIN();
  RUN_TEST(test_cross_core_transfer_is_lossless_and_ordered);
  UNITY_END();
}

void loop() {}
```

- [ ] **Step 2: Run it against the current code**

Run: `pio test -e esp32_test -f test_hw_ring_buffer_cross_core`
Expected: PASS (the non-ARM branch already uses `__atomic_thread_fence`). This establishes the cross-core guarantee before the cleanup.

- [ ] **Step 3: Replace the fence block in `lib/buffering/ring_buffer.c`**

Replace:
```c
// Orders the payload access against the index publish. On Cortex-M4 this is a
// DMB, identical to CMSIS __DMB(), without pulling in device headers.
#if defined(__arm__)
#define RB_BARRIER() __asm volatile("dmb" ::: "memory")
#else
#define RB_BARRIER() __atomic_thread_fence(__ATOMIC_SEQ_CST)
#endif
```
with:
```c
// Orders the payload access against the index publish. GCC emits MEMW on the
// ESP32 (Xtensa) and a full fence on the host.
#define RB_BARRIER() __atomic_thread_fence(__ATOMIC_SEQ_CST)
```

- [ ] **Step 4: Run on-board and host tests**

Run: `pio test -e esp32_test -f test_hw_ring_buffer_cross_core`
Expected: `1 Tests 0 Failures`, `PASSED`.

Run: `pio test -e native -f test_ring_buffer`
Expected: all `test_ring_buffer` cases pass.

- [ ] **Step 5: Commit**

```bash
git add lib/buffering/ring_buffer.c test/test_hw_ring_buffer_cross_core
git commit -m "buffering: portable fence, verified core0->core1 on ESP32"
```

---

### Task 4: NimBLE telemetry sink

**Files:**
- Create: `test/test_hw_ble/test_main.cpp`
- Rewrite: `lib/telemetry/ble_sink.cpp`
- Modify: `lib/telemetry/ble_sink.h` (header comment only)
- Modify: `lib/protocol/ble_payload.h:4` (comment)
- Modify: `test/test_hw_irq_loopback/test_main.cpp` (add BLE-load case)

**Interfaces:**
- Consumes: `ble_hrm_encode`, `ble_rr_to_1024`, `ble_plx_continuous_encode`, `ble_plx_features_encode`, `ble_beat_encode`, `ble_status_encode`, `ble_raw_encode`, `ble_raw_records_per_packet(uint16_t att_payload)`, length macros `BLE_HRM_MAX_LEN`, `BLE_PLX_CONT_LEN`, `BLE_PLX_FEATURES_LEN`, `BLE_BEAT_LEN`, `BLE_STATUS_LEN`, `BLE_RAW_RECORD_LEN` (all from `lib/protocol/ble_payload.h`, unchanged).
- Produces: `class BleSink` with the same public API as before (`BleSink(bool raw_enabled)`, `begin`, `publish_vitals`, `publish_beat`, `publish_raw`, `publish_status`, `wants_raw`).

- [ ] **Step 1: Write the test** `test/test_hw_ble/test_main.cpp`

```cpp
#include <Arduino.h>
#include <NimBLEDevice.h>
#include <unity.h>

#include "ble_sink.h"

namespace {

BleSink g_sink(false);

NimBLEService *service(const NimBLEUUID &uuid)
{
  return NimBLEDevice::getServer()->getServiceByUUID(uuid);
}

}  // namespace

void setUp(void) {}
void tearDown(void) {}

static void test_begin_starts_advertising(void)
{
  TEST_ASSERT_TRUE(g_sink.begin());
  TEST_ASSERT_TRUE(NimBLEDevice::getAdvertising()->isAdvertising());
}

static void test_standard_services_exist(void)
{
  NimBLEService *hrs = service(NimBLEUUID((uint16_t)0x180D));
  TEST_ASSERT_NOT_NULL(hrs);
  TEST_ASSERT_NOT_NULL(hrs->getCharacteristic(NimBLEUUID((uint16_t)0x2A37)));
  NimBLEService *plx = service(NimBLEUUID((uint16_t)0x1822));
  TEST_ASSERT_NOT_NULL(plx);
  TEST_ASSERT_NOT_NULL(plx->getCharacteristic(NimBLEUUID((uint16_t)0x2A5F)));
  TEST_ASSERT_NOT_NULL(plx->getCharacteristic(NimBLEUUID((uint16_t)0x2A60)));
}

static void test_body_sensor_location_is_finger(void)
{
  NimBLECharacteristic *bsl =
      service(NimBLEUUID((uint16_t)0x180D))->getCharacteristic(NimBLEUUID((uint16_t)0x2A38));
  TEST_ASSERT_NOT_NULL(bsl);
  NimBLEAttValue v = bsl->getValue();
  TEST_ASSERT_EQUAL(1, v.size());
  TEST_ASSERT_EQUAL_UINT8(3, v.data()[0]);
}

static void test_custom_service_exists(void)
{
  NimBLEService *cardio = service(NimBLEUUID("4f9a0001-7c1e-4b6d-9a2f-3e8c5d1b7a60"));
  TEST_ASSERT_NOT_NULL(cardio);
  TEST_ASSERT_NOT_NULL(cardio->getCharacteristic(NimBLEUUID("4f9a0002-7c1e-4b6d-9a2f-3e8c5d1b7a60")));
  TEST_ASSERT_NOT_NULL(cardio->getCharacteristic(NimBLEUUID("4f9a0003-7c1e-4b6d-9a2f-3e8c5d1b7a60")));
}

static void test_publish_without_central_is_safe_and_updates_beat(void)
{
  vitals_t v = {};
  g_sink.publish_vitals(v);
  beat_event_t b = {};
  b.rr_us = 800000;
  b.flags = VITALS_FLAG_HR_VALID;
  g_sink.publish_beat(b);
  telemetry_status_t st = {};
  g_sink.publish_status(st);
  TEST_ASSERT_FALSE(g_sink.wants_raw());

  NimBLECharacteristic *beat = service(NimBLEUUID("4f9a0001-7c1e-4b6d-9a2f-3e8c5d1b7a60"))
                                   ->getCharacteristic(NimBLEUUID("4f9a0002-7c1e-4b6d-9a2f-3e8c5d1b7a60"));
  TEST_ASSERT_EQUAL(BLE_BEAT_LEN, beat->getValue().size());
}

void setup()
{
  delay(2000);
  UNITY_BEGIN();
  RUN_TEST(test_begin_starts_advertising);
  RUN_TEST(test_standard_services_exist);
  RUN_TEST(test_body_sensor_location_is_finger);
  RUN_TEST(test_custom_service_exists);
  RUN_TEST(test_publish_without_central_is_safe_and_updates_beat);
  UNITY_END();
}

void loop() {}
```

- [ ] **Step 2: Run it to verify it fails**

Run: `pio test -e esp32_test -f test_hw_ble`
Expected: FAIL to compile (`bluefruit.h: No such file or directory`).

- [ ] **Step 3: Replace `lib/telemetry/ble_sink.cpp`**

```cpp
#include "ble_sink.h"

#include <NimBLEDevice.h>
#include <math.h>

#include "app_config.h"

namespace {

// Custom base 4f9a0000-7c1e-4b6d-9a2f-3e8c5d1b7a60; the low 16 bits of the
// first field are the short id.
const char *const kUuidService = "4f9a0001-7c1e-4b6d-9a2f-3e8c5d1b7a60";
const char *const kUuidBeat = "4f9a0002-7c1e-4b6d-9a2f-3e8c5d1b7a60";
const char *const kUuidStatus = "4f9a0003-7c1e-4b6d-9a2f-3e8c5d1b7a60";
const char *const kUuidRaw = "4f9a0004-7c1e-4b6d-9a2f-3e8c5d1b7a60";

constexpr uint16_t kUuidHrs = 0x180D;
constexpr uint16_t kUuidHrm = 0x2A37;
constexpr uint16_t kUuidBsl = 0x2A38;
constexpr uint16_t kUuidPlx = 0x1822;
constexpr uint16_t kUuidPlxCont = 0x2A5F;
constexpr uint16_t kUuidPlxFeat = 0x2A60;

constexpr uint8_t kBodySensorFinger = 3;
constexpr uint16_t kRawMtu = 247;
constexpr uint16_t kRawDataLen = 251;  // link-layer payload octets (Data Length Extension)
constexpr uint32_t kHrmKeepaliveMs = 2000;

NimBLEServer *g_server = nullptr;
NimBLECharacteristic *g_hrm = nullptr;
NimBLECharacteristic *g_plx_cont = nullptr;
NimBLECharacteristic *g_beat = nullptr;
NimBLECharacteristic *g_status = nullptr;
NimBLECharacteristic *g_raw = nullptr;

volatile uint16_t g_conn_hdl = BLE_HS_CONN_HANDLE_NONE;
bool g_raw_enabled = false;

class ServerCallbacks : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer *server, ble_gap_conn_desc *desc) override
  {
    g_conn_hdl = desc->conn_handle;
    if (g_raw_enabled) {
      server->setDataLen(desc->conn_handle, kRawDataLen);
    }
  }

  void onDisconnect(NimBLEServer *server, ble_gap_conn_desc *desc) override
  {
    if (desc->conn_handle == g_conn_hdl) {
      g_conn_hdl = BLE_HS_CONN_HANDLE_NONE;
    }
  }
};

ServerCallbacks g_server_callbacks;

bool connected() { return g_conn_hdl != BLE_HS_CONN_HANDLE_NONE; }

bool subscribed(NimBLECharacteristic *c) { return c != nullptr && c->getSubscribedCount() > 0; }

void notify(NimBLECharacteristic *c, const uint8_t *buf, size_t len)
{
  c->setValue(buf, len);
  c->notify();
}

}  // namespace

bool BleSink::begin()
{
  g_raw_enabled = raw_enabled_;
  NimBLEDevice::init(BLE_DEVICE_NAME);
  if (raw_enabled_) {
    NimBLEDevice::setMTU(kRawMtu);
  }
  g_server = NimBLEDevice::createServer();
  g_server->setCallbacks(&g_server_callbacks, false);

  NimBLEService *hrs = g_server->createService(NimBLEUUID(kUuidHrs));
  g_hrm = hrs->createCharacteristic(NimBLEUUID(kUuidHrm), NIMBLE_PROPERTY::NOTIFY,
                                    BLE_HRM_MAX_LEN);
  NimBLECharacteristic *bsl =
      hrs->createCharacteristic(NimBLEUUID(kUuidBsl), NIMBLE_PROPERTY::READ, 1);
  bsl->setValue(&kBodySensorFinger, 1);

  NimBLEService *plx = g_server->createService(NimBLEUUID(kUuidPlx));
  g_plx_cont = plx->createCharacteristic(NimBLEUUID(kUuidPlxCont), NIMBLE_PROPERTY::NOTIFY,
                                         BLE_PLX_CONT_LEN);
  NimBLECharacteristic *plx_feat = plx->createCharacteristic(
      NimBLEUUID(kUuidPlxFeat), NIMBLE_PROPERTY::READ, BLE_PLX_FEATURES_LEN);
  uint8_t feat[BLE_PLX_FEATURES_LEN];
  ble_plx_features_encode(feat);
  plx_feat->setValue(feat, sizeof(feat));

  NimBLEService *cardio = g_server->createService(kUuidService);
  g_beat = cardio->createCharacteristic(kUuidBeat, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY,
                                        BLE_BEAT_LEN);
  g_status = cardio->createCharacteristic(
      kUuidStatus, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY, BLE_STATUS_LEN);
  if (raw_enabled_) {
    g_raw = cardio->createCharacteristic(kUuidRaw, NIMBLE_PROPERTY::NOTIFY, kRawMtu - 3);
  }

  hrs->start();
  plx->start();
  cardio->start();

  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  adv->addServiceUUID(NimBLEUUID(kUuidHrs));
  adv->addServiceUUID(NimBLEUUID(kUuidPlx));
  adv->addTxPower();
  adv->setScanResponse(true);  // device name goes in the scan response
  adv->setMinInterval(32);     // 20 ms (0.625 ms units)
  adv->setMaxInterval(244);    // 152.5 ms
  return adv->start();
}

void BleSink::notify_hrm(uint16_t hr_bpm, bool contact, uint32_t rr_us)
{
  if (!subscribed(g_hrm)) {
    return;
  }
  uint8_t buf[BLE_HRM_MAX_LEN];
  const uint16_t rr = ble_rr_to_1024(rr_us);
  const size_t len = ble_hrm_encode(buf, hr_bpm, contact, &rr, rr_us ? 1 : 0);
  notify(g_hrm, buf, len);
  last_hrm_ms_ = millis();
}

void BleSink::publish_vitals(const vitals_t &v)
{
  last_vitals_ = v;
  if (!connected()) {
    return;
  }
  if (subscribed(g_plx_cont)) {
    uint8_t buf[BLE_PLX_CONT_LEN];
    ble_plx_continuous_encode(buf, &v);
    notify(g_plx_cont, buf, sizeof(buf));
  }
  // Without beats (no contact, warming up) keep the HR view current.
  if (millis() - last_hrm_ms_ >= kHrmKeepaliveMs) {
    const bool hr_ok = (v.flags & VITALS_FLAG_HR_VALID) != 0;
    notify_hrm(hr_ok ? (uint16_t)lroundf(v.hr_bpm) : 0,
               (v.flags & VITALS_FLAG_ECG_CONTACT) != 0, 0);
  }
}

void BleSink::publish_beat(const beat_event_t &b)
{
  uint8_t buf[BLE_BEAT_LEN];
  ble_beat_encode(buf, &b);
  g_beat->setValue(buf, sizeof(buf));
  if (!connected()) {
    return;
  }
  if (subscribed(g_beat)) {
    g_beat->notify();
  }
  if (b.flags & VITALS_FLAG_HR_VALID) {
    const float hr = (last_vitals_.flags & VITALS_FLAG_HR_VALID)
                         ? last_vitals_.hr_bpm
                         : (b.rr_us ? 60e6f / (float)b.rr_us : 0.0f);
    notify_hrm((uint16_t)lroundf(hr), (b.flags & VITALS_FLAG_ECG_CONTACT) != 0, b.rr_us);
  }
}

void BleSink::publish_status(const telemetry_status_t &s)
{
  uint8_t buf[BLE_STATUS_LEN];
  ble_status_encode(buf, &s);
  g_status->setValue(buf, sizeof(buf));
  if (connected() && subscribed(g_status)) {
    g_status->notify();
  }
}

bool BleSink::wants_raw() const
{
  return raw_enabled_ && connected() && subscribed(g_raw);
}

void BleSink::publish_raw(const raw_record_t &r)
{
  const uint16_t hdl = g_conn_hdl;
  if (hdl == BLE_HS_CONN_HANDLE_NONE) {
    raw_count_ = 0;
    return;
  }
  const uint16_t mtu = g_server->getPeerMTU(hdl);
  const size_t per_packet = mtu > 3 ? ble_raw_records_per_packet(mtu - 3) : 0;
  // A 23-byte MTU would need one notification per sample; wait for the
  // larger MTU requested on connect instead.
  if (per_packet < 4) {
    return;
  }
  raw_pending_[raw_count_++] = r;
  if (raw_count_ >= per_packet || raw_count_ >= kRawMaxRecords) {
    uint8_t buf[1 + kRawMaxRecords * BLE_RAW_RECORD_LEN];
    const size_t len = ble_raw_encode(buf, raw_pending_, raw_count_);
    notify(g_raw, buf, len);
    raw_count_ = 0;
  }
}
```

- [ ] **Step 4: Update the `lib/telemetry/ble_sink.h` header comment**

Replace:
```c
// Bluefruit GATT server:
```
with:
```c
// NimBLE GATT server:
```
and delete these two lines:
```c
// begin() starts the SoftDevice, so it must run before hal_timestamp_init():
// once the SoftDevice is up, PPI is configured through sd_ppi_* calls.
```

In `lib/protocol/ble_payload.h` line 4 replace `Arduino/Bluefruit` with `Arduino/NimBLE`.

- [ ] **Step 5: Run the BLE test**

Run: `pio test -e esp32_test -f test_hw_ble`
Expected: `5 Tests 0 Failures`, `PASSED`.

- [ ] **Step 6: Add the BLE-load case to `test/test_hw_irq_loopback/test_main.cpp`**

Add after the existing includes:
```cpp
#include "ble_sink.h"
```

Add after `test_edges_timestamped_idle`:
```cpp
// Bluetooth runs on core 0 and the GPIO ISR on core 1, so advertising must not
// move the latency budget.
static void test_edges_timestamped_while_ble_advertises(void)
{
  static BleSink sink(false);
  TEST_ASSERT_TRUE(sink.begin());
  delay(500);
  TEST_ASSERT_TRUE(hal_irq_attach_timestamped(0, PIN_TEST_SENSE, on_edge));
  const LatencyResult r = measure_edges();
  printf("ble: avg %lu us, max %lu us, missed %lu\n", (unsigned long)r.avg_us,
         (unsigned long)r.max_us, (unsigned long)r.missed);
  check_latency(r);
}
```

Add to `setup()` after `RUN_TEST(test_edges_timestamped_idle);`:
```cpp
  RUN_TEST(test_edges_timestamped_while_ble_advertises);
```

- [ ] **Step 7: Run the loopback test again**

Run: `pio test -e esp32_test -f test_hw_irq_loopback`
Expected: `5 Tests 0 Failures`, `PASSED`, with an `idle:` line and a `ble:` line, both avg < 20 µs and max < 50 µs.

- [ ] **Step 8: Commit**

```bash
git add lib/telemetry lib/protocol/ble_payload.h test/test_hw_ble test/test_hw_irq_loopback
git commit -m "telemetry: port BLE sink to NimBLE, latency verified under advertising"
```

---

### Task 5: Application layer (tasks, phases) + sensor integration test

**Files:**
- Create: `test/test_hw_sensors/test_main.cpp`
- Modify: `lib/app/acq_task.cpp`, `lib/app/dsp_task.cpp`, `lib/app/phase1.cpp`, `lib/app/phase3.cpp`, `lib/app/phase4.cpp`

**Interfaces:**
- Consumes: `hal_irq_attach_timestamped(uint8_t slot, uint8_t pin, hal_irq_edge_cb_t cb)` (Task 2), `APP_CORE`, `TASK_PRIO_ACQ`, `TASK_PRIO_DSP` (Task 1), `BleSink` (Task 4).
- Produces: unchanged `acq_*` and `dsp_*` APIs.

- [ ] **Step 1: Write the sensor test** `test/test_hw_sensors/test_main.cpp` (sensors wired per the pin map, no jumper needed)

```cpp
#include <Arduino.h>
#include <unity.h>

#include "acq_task.h"
#include "app_config.h"
#include "board_config.h"
#include "hal_timestamp.h"
#include "max30003/max30003.h"
#include "max30102/max30102.h"
#include "ring_buffer.h"
#include "sensor_setup.h"

namespace {

constexpr uint32_t kSettleMs = 1000;
constexpr uint32_t kWindowMs = 4000;

void drain(ring_buffer_t *rb)
{
  sample_t scratch[64];
  while (rb_pop_bulk(rb, scratch, 64) > 0) {
  }
}

void run_for(uint32_t ms)
{
  const uint32_t start = millis();
  while (millis() - start < ms) {
    drain(acq_rb_ecg());
    drain(acq_rb_ppg_red());
    drain(acq_rb_ppg_ir());
    delay(50);
  }
}

}  // namespace

void setUp(void) {}
void tearDown(void) {}

static void test_max30102_part_id(void)
{
  uint8_t part = 0, rev = 0;
  TEST_ASSERT_TRUE_MESSAGE(max30102_read_part_id(&part, &rev),
                           "no I2C ACK (check SDA=21, SCL=22, 3V3, GND, pull-ups)");
  TEST_ASSERT_EQUAL_HEX8(MAX30102_PART_ID_VALUE, part);
}

static void test_max30003_info(void)
{
  const uint32_t info = max30003_read_info();
  TEST_ASSERT_NOT_EQUAL_MESSAGE(0, info, "MISO stuck low or MAX30003 unpowered");
  TEST_ASSERT_NOT_EQUAL_MESSAGE(0xFFFFFF, info, "MISO stuck high: check CS=5, SCK=18, MISO=19");
}

static void test_both_sensors_configure(void)
{
  TEST_ASSERT_TRUE_MESSAGE(sensors_configure_ppg(), "MAX30102 config read-back mismatch");
  TEST_ASSERT_TRUE_MESSAGE(sensors_configure_ecg(), "MAX30003 config read-back mismatch");
}

static void test_interrupt_acquisition_rates(void)
{
  hal_timestamp_init();
  acq_init();
  TEST_ASSERT_TRUE(acq_start(nullptr));
  run_for(kSettleMs);
  acq_stats_t a;
  acq_get_stats(&a);
  run_for(kWindowMs);
  acq_stats_t b;
  acq_get_stats(&b);

  const float window_s = kWindowMs / 1000.0f;
  const float ecg_hz = (b.ecg_samples - a.ecg_samples) / window_s;
  const float ppg_hz = (b.ppg_samples - a.ppg_samples) / window_s;
  printf("ecg %.1f Hz (edges %lu, polled %lu, lat max %lu us) | ppg %.1f Hz (edges %lu, "
         "polled %lu, lat max %lu us)\n",
         ecg_hz, (unsigned long)(b.ecg_edges - a.ecg_edges),
         (unsigned long)(b.ecg_polled_reads - a.ecg_polled_reads),
         (unsigned long)b.ecg_latency_max_us, ppg_hz, (unsigned long)(b.ppg_edges - a.ppg_edges),
         (unsigned long)(b.ppg_polled_reads - a.ppg_polled_reads),
         (unsigned long)b.ppg_latency_max_us);

  TEST_ASSERT_FLOAT_WITHIN(ECG_SAMPLE_RATE_HZ * 0.02f, ECG_SAMPLE_RATE_HZ, ecg_hz);
  TEST_ASSERT_FLOAT_WITHIN(PPG_SAMPLE_RATE_HZ * 0.05f, PPG_SAMPLE_RATE_HZ, ppg_hz);
  TEST_ASSERT_EQUAL_UINT32(0, b.ecg_fifo_overflows);
  TEST_ASSERT_EQUAL_UINT32(0, b.ppg_fifo_overflows);
  TEST_ASSERT_EQUAL_UINT32(0, b.ecg_rb_overflows);
  TEST_ASSERT_EQUAL_UINT32(0, b.ppg_rb_overflows);
  TEST_ASSERT_EQUAL_UINT32(0, b.ecg_gaps - a.ecg_gaps);
  TEST_ASSERT_EQUAL_UINT32(0, b.ppg_gaps - a.ppg_gaps);
  TEST_ASSERT_EQUAL_UINT32(0, b.i2c_errors);
  TEST_ASSERT_LESS_OR_EQUAL_UINT32(2, b.ecg_polled_reads - a.ecg_polled_reads);
  TEST_ASSERT_LESS_OR_EQUAL_UINT32(2, b.ppg_polled_reads - a.ppg_polled_reads);
  TEST_ASSERT_FLOAT_WITHIN(1e6f / ECG_SAMPLE_RATE_HZ * 0.01f, 1e6f / ECG_SAMPLE_RATE_HZ,
                           b.ecg_period_us);
  TEST_ASSERT_FLOAT_WITHIN(1e6f / PPG_SAMPLE_RATE_HZ * 0.05f, 1e6f / PPG_SAMPLE_RATE_HZ,
                           b.ppg_period_us);
}

void setup()
{
  delay(2000);
  max30003_init_bus();
  max30102_init_bus();
  UNITY_BEGIN();
  RUN_TEST(test_max30102_part_id);
  RUN_TEST(test_max30003_info);
  RUN_TEST(test_both_sensors_configure);
  RUN_TEST(test_interrupt_acquisition_rates);
  UNITY_END();
}

void loop() {}
```

- [ ] **Step 2: Run it to verify it fails**

Run: `pio test -e esp32_test -f test_hw_sensors`
Expected: FAIL to compile in `lib/app/acq_task.cpp` (`TASK_PRIO_HIGH` / `TS_PPI_CH_ECG` not declared).

- [ ] **Step 3: Port `lib/app/acq_task.cpp`**

Replace:
```cpp
constexpr uint32_t kTaskStackWords = 1024;
```
with:
```cpp
constexpr uint32_t kTaskStackBytes = 4096;  // ESP32 FreeRTOS sizes stacks in bytes
```

Replace:
```cpp
TaskHandle_t g_task = nullptr;
TaskHandle_t g_consumer = nullptr;
```
with:
```cpp
TaskHandle_t g_task = nullptr;
TaskHandle_t g_consumer = nullptr;

// Guards the edge time/count pair shared between the ISRs and the task.
portMUX_TYPE g_edge_mux = portMUX_INITIALIZER_UNLOCKED;
```

Replace both edge callbacks:
```cpp
void IRAM_ATTR on_ecg_edge(uint32_t t_edge_us)
{
  portENTER_CRITICAL_ISR(&g_edge_mux);
  g_ecg_edge_us = t_edge_us;
  g_ecg_edge_count = g_ecg_edge_count + 1;
  portEXIT_CRITICAL_ISR(&g_edge_mux);
  BaseType_t woken = pdFALSE;
  xTaskNotifyFromISR(g_task, kNotifyEcg, eSetBits, &woken);
  if (woken) {
    portYIELD_FROM_ISR();
  }
}

void IRAM_ATTR on_ppg_edge(uint32_t t_edge_us)
{
  portENTER_CRITICAL_ISR(&g_edge_mux);
  g_ppg_edge_us = t_edge_us;
  g_ppg_edge_count = g_ppg_edge_count + 1;
  portEXIT_CRITICAL_ISR(&g_edge_mux);
  BaseType_t woken = pdFALSE;
  xTaskNotifyFromISR(g_task, kNotifyPpg, eSetBits, &woken);
  if (woken) {
    portYIELD_FROM_ISR();
  }
}
```

In `take_edge` replace `taskENTER_CRITICAL();` with `portENTER_CRITICAL(&g_edge_mux);` and `taskEXIT_CRITICAL();` with `portEXIT_CRITICAL(&g_edge_mux);`.

Replace the body of `acq_start`:
```cpp
bool acq_start(TaskHandle_t consumer)
{
  g_consumer = consumer;
  if (xTaskCreatePinnedToCore(acq_task, "acq", kTaskStackBytes, nullptr, TASK_PRIO_ACQ, &g_task,
                              APP_CORE) != pdPASS) {
    return false;
  }
  bool ok = hal_irq_attach_timestamped(kSlotEcg, PIN_ECG_INTB, on_ecg_edge) &&
            hal_irq_attach_timestamped(kSlotPpg, PIN_PPG_INT, on_ppg_edge);
  // Lines may already be low from samples queued before the interrupts were
  // attached; the stuck-line check in the task drains them on its first pass.
  xTaskNotify(g_task, 0, eNoAction);
  return ok;
}
```

- [ ] **Step 4: Port `lib/app/dsp_task.cpp`**

Add `#include "board_config.h"` after `#include "app_config.h"`.

Replace:
```cpp
constexpr uint32_t kTaskStackWords = 1024;
```
with:
```cpp
constexpr uint32_t kTaskStackBytes = 8192;  // ESP32 FreeRTOS sizes stacks in bytes
```

Replace:
```cpp
  return xTaskCreate(dsp_task, "dsp", kTaskStackWords, nullptr, TASK_PRIO_NORMAL, &g_task) ==
         pdPASS;
```
with:
```cpp
  return xTaskCreatePinnedToCore(dsp_task, "dsp", kTaskStackBytes, nullptr, TASK_PRIO_DSP,
                                 &g_task, APP_CORE) == pdPASS;
```

- [ ] **Step 5: Update phase messages**

`lib/app/phase1.cpp`, in `check_ecg`, replace:
```cpp
    Serial.println(info == 0 ? "  MISO stuck low or chip unpowered"
                             : "  MISO stuck high: check CS (D10), SCK, MISO wiring");
```
with:
```cpp
    if (info == 0) {
      Serial.println("  MISO stuck low or chip unpowered");
    } else {
      Serial.printf("  MISO stuck high: check CS (GPIO %d), SCK (GPIO %d), MISO (GPIO %d)\n",
                    PIN_ECG_CS, PIN_ECG_SCK, PIN_ECG_MISO);
    }
```

`lib/app/phase3.cpp`: replace the first line
```cpp
// Phase 3: GPIOTE interrupts, hardware timestamps and ring buffers.
```
with:
```cpp
// Phase 3: GPIO interrupts, ISR timestamps and ring buffers.
```
and replace `(GPIOTE/PPI allocation failed)` with `(interrupt attach failed)`.

`lib/app/phase4.cpp`: replace the header lines
```cpp
//   acq task (HIGH)    : INTB/INT edges -> burst FIFO reads -> ring buffers
//   dsp task (NORMAL)  : ring buffers -> filters, QRS, PPG, SpO2, PAT -> queues
//   loop task (LOW)    : queues -> telemetry sinks (USB serial, BLE)
```
with:
```cpp
//   acq task (prio 5, core 1)  : INTB/INT edges -> burst FIFO reads -> ring buffers
//   dsp task (prio 3, core 1)  : ring buffers -> filters, QRS, PPG, SpO2, PAT -> queues
//   loop task (prio 1, core 1) : queues -> telemetry sinks (USB serial, BLE on core 0)
```
delete:
```cpp
  // Sinks start first: BLE brings up the SoftDevice, which must own PPI
  // before hal_timestamp routes the GPIOTE events.
```
and replace `(GPIOTE/PPI allocation failed)` with `(interrupt attach failed)`.

- [ ] **Step 6: Check no nRF leftovers in code**

Run: `rg -n -i "nrf|bluefruit|softdevice|gpiote|\bppi\b|tinyusb|easydma|TASK_PRIO_(HIGH|NORMAL|LOW)|taskENTER_CRITICAL\(\)" lib src include test`
Expected: no output.

- [ ] **Step 7: Build all four phases**

Run: `pio run -e esp32_phase1 -e esp32_phase2 -e esp32_phase3 -e esp32`
Expected: four `SUCCESS` lines, no warnings from `lib/` or `src/`.

- [ ] **Step 8: Run the sensor test** (sensors wired)

Run: `pio test -e esp32_test -f test_hw_sensors`
Expected: `4 Tests 0 Failures`, `PASSED`, and a line like `ecg 256.0 Hz (edges 64, polled 0, ...) | ppg 100.0 Hz (edges 23, polled 0, ...)`.

- [ ] **Step 9: Run every test**

Run: `pio test -e native && pio test -e esp32_test`
Expected: native 53/53; on-board 5 suites `PASSED` (jumper 25-33 and sensors both connected).

- [ ] **Step 10: Commit**

```bash
git add lib/app test/test_hw_sensors
git commit -m "app: pin acq/dsp tasks to core 1, spinlock edge handoff, sensor integration test"
```

---

### Task 6: Documentation and tools

**Files:**
- Modify: `README.md`, `FIRMWARE_PLAN.md`, `tools/serial_logger.py` (docstring), `tools/plot_serial.py` (docstring)

- [ ] **Step 1: Tools docstrings**

In `tools/serial_logger.py` and `tools/plot_serial.py` replace every `/dev/ttyACM0` with `/dev/ttyUSB0`. In `serial_logger.py` replace the help text `"serial port, e.g. /dev/ttyACM0 or COM5"` with `"serial port, e.g. /dev/ttyUSB0 or COM5"`. Baud defaults stay `115200`.

- [ ] **Step 2: README**

Make these replacements in `README.md`:
- Hardware line: MCU is "NodeMCU-32S v1.1 (ESP32-WROOM-32, CP2102 USB-serial), BLE 4.2 via NimBLE".
- Environments table:

| Env | Phase | Purpose |
|---|---|---|
| `esp32_phase1` | 1 | Bus and silicon sanity check |
| `esp32_phase2` | 2 | Register config + polling CSV |
| `esp32_phase3` | 3 | Timestamped interrupts + ring buffers |
| `esp32` | 4 (default) | Full DSP and telemetry over USB serial and BLE |
| `esp32_test` | - | On-board tests (`test/test_hw_*`) |
| `native` | - | Host unit tests |

- Wiring table: the pin map table from this plan.
- Interrupt sentence: "INTB and INT are open-drain, and the firmware enables the ESP32 internal pull-ups (GPIO 26, 27)."
- Timestamping section: replace TIMER3/GPIOTE/PPI text with "The GPIO ISR (IRAM, core 1) reads `esp_timer` first; measured latency is printed by `test_hw_irq_loopback`."
- Replace the Feather/BT840 bootloader and `nrfjprog`/`pyocd` flashing section with: "Flash with `pio run -e esp32 -t upload`. If upload stalls at `Connecting...`, hold the BOOT button until writing starts. Serial monitor: `pio device monitor` (115200 baud, `/dev/ttyUSB0`)."
- Add an "On-board tests" section listing the five suites, what each needs (jumper 25-33 for loopback, sensors for `test_hw_sensors`), and `pio test -e esp32_test -f <suite>`.
- Every `extends = env:feather_nrf52840` example becomes `extends = env:esp32`.

- [ ] **Step 3: FIRMWARE_PLAN.md**

Add at the top, under the title:
```markdown
> MCU changed to the ESP32 NodeMCU-32S. Hardware-layer details (timer, interrupts, BLE stack, pins) in this document describe the old nRF52840 build; see `ESP32_TRANSITION_PLAN.md` and `README.md` for the current ones.
```
and update the framework line (line 12) to: "Framework: Arduino-ESP32 2.0.17 (FreeRTOS, dual core) + NimBLE-Arduino, built with PlatformIO."

- [ ] **Step 4: Verify**

Run: `rg -n -i "feather|bt840|nrfjprog|gpiote|bluefruit|ttyACM" README.md tools`
Expected: no output.

- [ ] **Step 5: Commit**

```bash
git add README.md FIRMWARE_PLAN.md tools/serial_logger.py tools/plot_serial.py
git commit -m "docs: ESP32 wiring, environments, flashing and on-board tests"
```

---

### Task 7: Hardware acceptance (manual, with the user)

**Files:** none (results recorded in `recordings/`).

- [ ] **Step 1: Phase 1** - `pio run -e esp32_phase1 -t upload && pio device monitor`
Expected: `[PASS] MAX30102 PART_ID=0x15`, `[PASS] MAX30003 INFO=0x5xxxxx`, `RESULT: PASS`, LED single slow blink.

- [ ] **Step 2: Phase 2** - `pio run -e esp32_phase2 -t upload`, then record 20 s:
`.venv/bin/python tools/serial_logger.py /dev/ttyUSB0 -o recordings/esp32_sample20.csv -d 20`
Expected: `# rates ecg=256.0 Hz ppg=~100 Hz | overflows ecg=0 ppg=0`, same as the Feather `recordings/sample20.csv`.

- [ ] **Step 3: Phase 3** - `pio run -e esp32_phase3 -t upload && pio device monitor`
Expected: stats lines with 0 gaps, 0 FIFO overflows, 0 ring-buffer overflows, polled reads not increasing.

- [ ] **Step 4: Phase 4** - `pio run -e esp32 -t upload && pio device monitor`
Expected: `# Phase 4: DSP + telemetry running`, then `V,` and `B,` lines with a finger on the PPG and electrodes held. In the nRF Connect phone app, "CardioRing" shows Heart Rate (0x180D), Pulse Oximeter (0x1822) and the custom service; enabling notify on 0x2A37 shows heart rate updates.

- [ ] **Step 5: Report the pin table to the user** (the pin map above) together with the measured loopback latency and the Phase 2 rates.
