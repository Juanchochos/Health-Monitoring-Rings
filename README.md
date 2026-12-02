# CardioRing firmware

Firmware for a cardiovascular-monitoring ring:
- **MCU:** NodeMCU-32S v1.1 (ESP32-WROOM-32, CP2102 USB-serial), BLE 4.2 via NimBLE.
- **ECG:** MAX30003 over SPI.
- **PPG:** MAX30102 over I2C.

It reports heart rate (ECG), pulse rate and SpO2 (PPG), and pulse arrival time (PAT, from the R-peak to the PPG foot and to the PPG peak). Output goes over USB serial and BLE.

`docs/FIRMWARE_PLAN.md` contains the full design; `docs/` also holds the ESP32 transition plan and meeting notes.

## Layout

| Path | Contents |
| --- | --- |
| `include/board_config.h` | Every pin, bus, and peripheral instance (the only place wiring is defined) |
| `include/app_config.h` | Sample rates, gains, filter corners, thresholds, telemetry options |
| `lib/hal`, `lib/drivers` | SPI/I2C/LED/timestamp/IRQ HAL, MAX30003 and MAX30102 drivers |
| `lib/buffering` | Lock-free SPSC ring buffer of `{timestamp_us, raw_sample}` |
| `lib/dsp` | Filters, Pan-Tompkins, PPG processor, SpO2, PAT, rate tracking, pipeline (plain C) |
| `lib/protocol` | BLE payload encoders and shared telemetry types (plain C) |
| `lib/telemetry` | `TelemetrySink` interface, USB serial sink, BLE sink |
| `lib/app` | Phase entry points, acquisition task, DSP task |
| `test/` | Unity host tests (`pio test -e native`) and on-board tests (`test/test_hw_*`, `pio test -e esp32_test`) |
| `tools/` | Serial logger and live plotter |
| `webapp/` | Local Web Bluetooth dashboard: live values and ECG / PPG IR / PPG red waveforms (see `webapp/README.md`) |

## Setup

```bash
uv tool install platformio          # or: pip install platformio
pip install -r tools/requirements.txt
```

### Wiring

| Signal | ESP32 GPIO | Board label | Connects to |
| --- | --- | --- | --- |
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

All pins exist on both the 30-pin and 38-pin NodeMCU-32S layouts. GPIO 34-39 are avoided (input only, no pull-ups). GPIO 5 and 2 are boot-strapping pins but safe here: CS idles high and the LED does not hold GPIO 2 high at reset. `include/board_config.h` is authoritative if this table ever differs.

INTB and INT are open-drain, and the firmware enables the ESP32 internal pull-ups (GPIO 26, 27). The MAX30003WING supplies FCLK from its own 32.768 kHz crystal.

### Timestamping

The GPIO ISR (IRAM, core 1) reads `esp_timer` first; measured latency is printed by `test_hw_irq_loopback`. The ISR only stores the edge time and notifies the acquisition task, which does the SPI/I2C burst reads. Bluetooth runs on core 0, so radio work does not delay an edge timestamp.

### Flashing and serial monitor

Flash with `pio run -e esp32 -t upload`. If upload stalls at `Connecting...`, hold the BOOT button until writing starts. Serial monitor: `pio device monitor` (115200 baud, `/dev/ttyUSB0`).

## Phases

Each phase is a separate environment. All phases stay buildable for bring-up diagnostics.

```bash
pio run -e <env> -t upload && pio device monitor
```

| Env | Phase | What it does |
| --- | --- | --- |
| `esp32_phase1` | 1 | Bus and silicon sanity check: reads MAX30102 PART_ID (must be 0x15) and MAX30003 INFO (non-zero) every 5 s. Prints PASS/FAIL, and runs an I2C scan on failure. |
| `esp32_phase2` | 2 | Register config + polling CSV: full register configuration of both ICs, then polled FIFO reads streamed as `timestamp_us,ecg,red,ir` CSV. |
| `esp32_phase3` | 3 | Timestamped interrupts + ring buffers: GPIO ISR timestamps, burst reads into ring buffers, and the same CSV. Prints `#` stats every 5 s (rates, overflows, gaps, latency). |
| `esp32` | 4 (default) | Full DSP and telemetry over USB serial and BLE. |
| `esp32_test` | - | On-board tests (`test/test_hw_*`) |
| `native` | - | Host unit tests |

Recording and plotting:

```bash
python tools/serial_logger.py /dev/ttyUSB0 -o recordings/rest.csv -d 120
python tools/plot_serial.py /dev/ttyUSB0 --seconds 5      # raw CSV modes
```

### LED codes

| Blinks | Meaning |
| --- | --- |
| 1 (repeating, Phase 1) | Both sensors pass |
| 2 | MAX30102 identity or configuration failed |
| 3 | MAX30003 identity or configuration failed |
| 4 | Both failed (Phase 1) |
| 5 | Acquisition start failed |
| 6 | DSP task start failed |
| Short flash per heartbeat | Phase 4 running with a valid HR |

### Phase 4 serial output

With `TELEMETRY_SERIAL_MODE = TELEM_SERIAL_VITALS` (the default), the firmware prints:

```
V,t_us,hr_bpm,pr_bpm,spo2_pct,r_ratio,pat_foot_us,pat_peak_us,flags,pi_pct   (1 Hz)
B,r_peak_t_us,rr_us,pat_foot_us,pat_peak_us,flags                           (per R-peak)
# status flags=... ecg=256.0Hz ppg=100.0Hz ecg_fifo_ovf=0 ... pi=2.31%        (every 5 s)
```

`TELEM_SERIAL_RAW` brings back the Phase 2/3 raw CSV, with vitals and beats as `#` lines. `serial_logger.py` splits the streams into `<out>.csv`, `<out>_vitals.csv`, `<out>_beats.csv`, and `<out>.log`.

The flags byte is a bit field:

| Bit | Value | Meaning |
| --- | --- | --- |
| 0 | 0x01 | ECG contact |
| 1 | 0x02 | Finger present (PPG) |
| 2 | 0x04 | HR valid |
| 3 | 0x08 | PR valid |
| 4 | 0x10 | SpO2 valid |
| 5 | 0x20 | PAT valid |

A value is valid only after contact plus a 3 s and 3-beat warm-up. Validity clears as soon as contact is lost. Vitals PAT is the median of the last 8 beats, and `B` lines carry per-beat PAT.

### BLE

The device advertises as `CardioRing` using the NimBLE stack (BLE 4.2, running on core 0). It is visible in nRF Connect and in any app that understands the standard Heart Rate and Pulse Oximeter services.

| Service | Characteristic | Format |
| --- | --- | --- |
| Heart Rate 0x180D | 0x2A37 Measurement (notify) | Flags (contact supported and detected), HR uint8, RR in 1/1024 s |
| | 0x2A38 Body Sensor Location | `3` (finger) |
| Pulse Oximeter 0x1822 | 0x2A5F PLX Continuous (notify, 1 Hz) | flags=0, SpO2 SFLOAT, PR SFLOAT (NaN = 0x07FF when invalid) |
| | 0x2A60 PLX Features | `0x0000` |
| `4f9a0001-7c1e-4b6d-9a2f-3e8c5d1b7a60` | `...0002` Beat/PAT (read, notify) | u16 seq, u32 r_peak_t_us, u32 rr_us, u32 pat_foot_us, u32 pat_peak_us, u8 flags |
| | `...0003` Status (read, notify, 5 s) | u16 seq, u8 flags, u32 ecg_fifo_ovf, u32 ppg_fifo_ovf, u32 rb_ovf, u32 gaps, u16 i2c_err |
| | `...0004` Raw (notify) | u16 seq, u8 n, then n × {u32 t_us, i32 ecg, i32 red, i32 ir} |
| | `...0005` Ping (write, write without response, notify) | Write u32 token; the echo notification is u32 token, u32 device t_us |

All integers are little-endian. `seq` is a per-characteristic counter that advances once per notification actually sent and wraps at 65535; a gap seen by the client is a packet lost between the firmware's `notify()` and the client (Bluetooth stack buffers on either side, the host OS, or a disconnect). Drops in the firmware's own queues happen before numbering and are not included. The ping echo is sent from the NimBLE host task on core 0 and its `t_us` is on the same clock as every sample timestamp, so a client can estimate both the round-trip time and the device-to-client clock offset. The web app and firmware must come from the same version: older firmware sends packets without `seq` and has no ping characteristic.

The raw characteristic is built in by default (`BLE_RAW_STREAM_ENABLE=1`; set it to 0 to remove it). Raw records are only produced while a client is subscribed. The ESP32 sets a preferred 247-byte MTU and asks for the 251-byte data length, but the BLE central must start the MTU exchange; until it does, the raw stream stays idle. The ESP32 is BLE 4.2, so the raw stream runs on the 1M PHY only (no 2M PHY); throughput is lower than on a BLE 5 part.

### Configuration

Tunables live in `include/app_config.h`. The telemetry switches (`TELEMETRY_SERIAL_MODE`, `BLE_ENABLE`, `BLE_RAW_STREAM_ENABLE`) can also be set per environment, for example:

```ini
[env:esp32_raw]
extends = env:esp32
build_flags = ${env:esp32.build_flags} -DTELEMETRY_SERIAL_MODE=1
```

Two values matter for absolute numbers:
- `ECG_AFE_LATENCY_US`: set to 113610 us (MAX30003 at 256 sps, 40 Hz DLPF, from the Analog Devices application note "Chips to Measure ECG and PPG with Temporal Correlation", Table 1, measured with the DHPF bypassed). Recompute it if the ECG rate or DLPF changes. `PPG_AFE_LATENCY_US` stays 0 (about 0.4 ms, below the other timing errors).
- `SPO2_COEF_*`: still the generic Maxim reference curve, which is uncalibrated. Calibrate against a reference oximeter before quoting SpO2.

## Host tests

```bash
pio test -e native
```

| Suite | Checks |
| --- | --- |
| `test_ring_buffer` | Empty and full cases, wrap at 2^32, overflow counting, two-thread SPSC stress |
| `test_timestamp_recon` | ±1 % oscillator drift stays within 1 sample over 60 s; outlier rejection; latency removal |
| `test_biquad` | Butterworth responses, more than 30 dB at 60 Hz, priming, analytic group delay against a measured tone burst |
| `test_pan_tompkins` | Synthetic ECG with wander, 60 Hz, noise, inverted polarity, and a 50→150 bpm ramp: ≥ 99 % sensitivity and PPV, R-peak error ≤ 1 sample |
| `test_ppg` | Foot and peak within ±4 ms per beat on low-noise PPG (also with 2 % baseline drift); RMS bounds under noise |
| `test_spo2` | Curve, pairing, median, and ratio of ratios reproduced within 2 % through the full PPG chain |
| `test_perfusion` | Perfusion index: AC/DC in %, 3-beat minimum, outlier-robust median, reset, and linear scaling with perfusion through the PPG chain |
| `test_pat` | Matcher, outliers, and the rate tracker; full pipeline gives PAT within ±4 ms of a known 250 ms delay; HR, PR, and SpO2 correct; contact and finger loss clear flags |
| `test_ble_payload` | Byte-exact SFLOAT, HRM, PLX, beat, status, and raw encodings |

## On-board tests

These run on the ESP32 itself (`esp32_test` env, suites in `test/test_hw_*`):

```bash
pio test -e esp32_test -f <suite>
```

| Suite | Checks | Needs |
| --- | --- | --- |
| `test_hw_timebase` | Timestamp is monotonic, runs at 1 MHz (against the CPU cycle counter), and matches `esp_timer` | Board only |
| `test_hw_irq_loopback` | 1000 edges with none missed, timestamp never before the edge, ISR latency (also while BLE advertises) | Board, jumper GPIO 25 to GPIO 33 |
| `test_hw_ring_buffer_cross_core` | 500 000 samples core 0 to core 1: none lost, reordered, or torn | Board only |
| `test_hw_ble` | NimBLE starts, all services and characteristics exist, advertising works, publishing with no central connected is safe | Board only |
| `test_hw_sensors` | PART_ID and INFO, config read-back, 4 s of interrupt acquisition at 256 Hz and 100 Hz with no overflows or gaps | Board with both sensors wired |

These suites have not been run on a board. The system itself was validated with real recordings instead (see `docs/HANDOFF_hardware_validation.md`).

## Implementation notes

- **Lead-off.** It is read from the MAX30003 STATUS register on every FIFO service, not routed to INTB. DCLOFFINT would hold INTB low for as long as an electrode is off, which would stall the FIFO interrupt path.
- **Edge timestamps.** They are used only when exactly one new edge arrived for a batch at or above the FIFO threshold. Every other batch is timestamped by polling, counted in `polled=` in the stats. The stuck-line retry (re-read while the INT pin is still low) skips a line that has an unserviced edge pending, so a new edge is never consumed as a polled read.
- **PPG timing signal.** Foot and peak are timed on an 8 Hz low-pass copy of the PPG, which avoids the 0.5 Hz high-pass phase distortion. A 5 Hz corner would widen the upstroke and bias the foot by about 4 ms. The baseline through consecutive pulse troughs is removed before the peak search, so respiratory or drift tilt doesn't move the peak.
- **PPG latency.** A PPG beat is final once the next pulse's upstroke starts, so beat events (and their PAT) arrive about one beat late. Without a following pulse, a 2 s timeout finalizes it.
