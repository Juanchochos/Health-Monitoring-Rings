# Validation results and test plan (for the research paper)

Measured on the real board (ESP32 NodeMCU-32S, MAX30003 ECG, MAX30102 PPG), Phase 3 and Phase 4 firmware, battery-powered laptop. **One subject, 30 s analysis windows (first 8 s skipped).** Treat these as feasibility results, not population statistics.

Reproduce any number with:

```bash
.venv/bin/python tools/validation_metrics.py recordings/<file>.csv
```

Recordings are git-ignored (`recordings/`), so the CSV files stay on the machine that made them.

## Definitions

- ECG amplitude: 1 V / (2^17 x 20) = 0.381 uV per count (datasheet formula for gain 20; not checked against a known input signal).
- Noise: RMS of the ECG minus a 0.6 s moving-median baseline, excluding +/-100 ms around each R-peak.
- Baseline excursion: max minus min of that median baseline over the window.
- PPG AC/DC: median of 1.2 s peak-to-peak of the 0.6 to 3.5 Hz bandpassed signal, divided by the mean raw count.
- Spectral purity: share of 0.6 to 3.5 Hz power within 0.15 Hz of the strongest peak.
- R to PPG peak delay: from each R-peak to the minimum of the bandpassed raw IR (more blood means fewer reflected counts) within 0.1 to 0.6 s.

## Results from existing recordings

| Subsystem | Parameter | Result | Source |
| --- | --- | --- | --- |
| ECG | Morphology, amplitude, baseline | R amplitude 859 uV (beat-to-beat variation 3 %), noise 99 uV rms, R/noise 8.7, baseline excursion 161 uV, 60 Hz power 0.3 % | `phase3_fix` |
| ECG | Derived BPM | 68.9 bpm; 37 beats; RR 0.79 to 0.96 s; SDNN 46 ms; RMSSD 46 ms; 0 beats outside 0.4 to 1.5 s | `phase3_fix` |
| ECG | BPM vs independent reference | **Not done** (see to-do) | |
| ECG | Contact stability | Partial: contact loss clears HR and PAT flags and the pulse rate continues (Phase 4 capture). No repeated-placement data. | `phase4_serial.txt` |
| PPG | Raw red/IR waveforms | Recorded. DC about 134,000 (IR), 113,000 (red) counts | `phase3_fix` |
| PPG | Pulse rate | 69.4 bpm (IR and red agree), spectral purity 69 % | `phase3_fix` |
| PPG | AC/DC | IR 0.55 %, red 0.27 %; red/IR ratio of ratios R = 0.63 | `phase3_fix` |
| PPG | Lighting sensitivity | Done, see "PPG lighting sensitivity" below. No lighting effect larger than run-to-run variation. | `light_dark`, `light_bright`, `light_room2`, `light_room3` |
| PPG | Placement and movement | Done, see "PPG placement, pressure and movement" below. Medium pressure best; firm removes pulse; movement raises noise 3 to 5 times. | `place_*` |
| Firmware | Sample rate from device timestamps | ECG 256.01 Hz (spacing sd 0.3 us); PPG 100.16 samples/s; zero FIFO or ring-buffer overflows and gaps | `phase3_fix` |
| Firmware | Driver functionality | Phase 1 identity checks pass; Phase 2 register read-back passes; no FIFO overflows in Phases 3 and 4. On-board suites (`pio test -e esp32_test`, 5 suites, 19 cases) all pass; see "On-board test suites" below. | Phase 1 to 4 runs, `esp32_test` |
| Firmware | Algorithm verification | 66 host tests pass (R-peak sensitivity and PPV on synthetic ECG, PPG foot/peak within 4 ms, PAT within 4 ms of a known 250 ms delay, SpO2 curve). No comparison against a manually checked recording yet. | `pio test -e native` |
| BLE | Packet loss, sequence gaps | **Not done.** The protocol has no sequence numbers; raw records carry a 32-bit device timestamp every 3.9 ms, so gaps can be counted. | |
| Application | Display correctness | Partial: 10 web decoder tests use the same byte vectors as the firmware tests. Live values vs display not compared. | `webapp/decode.test.mjs` |
| Integration | ECG/PPG time alignment | R to PPG peak delay 322 ms, sd 17 ms (n = 37) with hardware timestamps. The same measurement with timed-read timestamps (Phase 2, `both_battery`) gave sd 59 ms (n = 35). | `phase3_fix`, `both_battery` |

### Additional clean recordings (same method)

| Recording | Firmware | ECG BPM | PPG BPM | Difference | PPG AC/DC (IR) | R to PPG peak (sd) | Note |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `phase3_fix` | Phase 3, after fixes | 68.9 | 69.4 | 0.5 | 0.55 % | 322 ms (17) | 113.6 ms ECG delay removed |
| `phase3_int3` | Phase 3, before delay fix | 75.7 | 75.2 | 0.5 | 1.78 % | 223 ms (13) | add 113.6 ms for comparison: 337 ms |
| `both_battery` | Phase 2 | 65.7 | 65.6 | 0.1 | 0.19 % | 210 ms (59) | timed reads, no hardware timestamps |

Phase 4 serial capture (60 s, `phase4_serial.txt`): ECG heart rate median 71.2 bpm, PPG pulse rate 70.9 bpm, mean difference 0.7 bpm; PAT to foot 234 ms (232 to 251), PAT to peak 291 ms (288 to 305); SpO2 99.2 to 99.4 % (uncalibrated curve); valid after about 10 s.

### PPG lighting sensitivity

PPG only, same finger, 40 s recordings, 32 s analysed. Light source for "bright": iPhone flashlight about 15 cm from the finger. Room = normal ceiling light. Interrupt acquisition was healthy in all four runs (PPG about 100.2 samples/s, no overflows or gaps, INT latency about 12 us). A first room recording (`light_room`) was discarded because the INT wire was faulty during it.

| Condition | Recording | IR DC (counts) | IR AC/DC | Red AC/DC | Pulse rate | IR SNR | Spectral purity | Ratio R | Saturation |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Dark | `light_dark` | 124,769 | 2.45 % | 1.16 % | 60.0 | 8.8 | 83 % | 0.448 | 0 % |
| Flashlight 15 cm | `light_bright` | 129,471 | 2.18 % | 0.99 % | 61.9 | 12.0 | 76 % | 0.457 | 0 % |
| Room (run 1) | `light_room2` | 132,148 | 2.73 % | 1.22 % | 61.9 | 17.2 | 82 % | 0.442 | 0 % |
| Room (run 2) | `light_room3` | 125,435 | 3.52 % | 1.67 % | 60.0 | 12.9 | 76 % | 0.489 | 0 % |

Findings:
- Two identical room-light runs differ in AC/DC by 0.8 percentage points (2.73 % vs 3.52 %), more than the dark vs flashlight difference (2.45 % vs 2.18 %). Differences between lighting conditions are therefore within run-to-run (finger placement and pressure) variation.
- Pulse rate is 60 to 62 bpm in all runs; ratio R is 0.44 to 0.49; no saturation.
- IR DC varies by about 6 % across runs without following brightness.
- Limits: one subject, one run per lit condition, steady light only (no 100/120 Hz mains flicker lamp tested). ECG numbers printed by the script for these files are meaningless (no ECG electrodes connected).

### PPG placement, pressure and movement

PPG only, same finger, 40 s recordings, 32 s analysed, finger lifted and re-placed between runs. All runs: PPG about 100.1 to 100.2 samples/s, no overflows or gaps, INT latency about 12 us. Two earlier attempts (`place_light2` first take, `place_move` first take) were discarded: one file was corrupted, the other lost the INT line partway (88.7 samples/s, 346 FIFO overflows).

| Condition | Recording | IR DC | IR AC/DC | Red AC/DC | IR SNR | Spectral purity | Pulse rate (bpm) |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Light pressure | `place_light1` | 110,761 | 1.52 % | 0.82 % | 5.1 | 56 % | 58.1 |
| Light pressure | `place_light2` | 106,021 | 3.27 % | 2.24 % | 8.0 | 48 % | 60.0 |
| Medium pressure | `place_med1` | 127,839 | 2.14 % | 0.97 % | 8.5 | 73 % | 58.2 |
| Medium pressure | `place_med2` | 120,297 | 3.26 % | 1.52 % | 19.5 | 74 % | 58.2 |
| Firm pressure | `place_firm1` | 126,775 | 0.16 % | 0.19 % | 3.9 | 32 % | no valid pulse (37.5 = noise peak) |
| Firm pressure | `place_firm2` | 123,630 | 0.17 % | 0.20 % | 3.5 | 26 % | no valid pulse (37.5 = noise peak) |
| Finger movement (medium) | `place_move2` | 125,255 | 4.00 % (motion inflated) | 2.33 % | 5.3 | 34 % | 54.4 IR / 52.5 red (unreliable) |

Findings:
- Medium pressure gave the best signal quality (spectral purity 73 to 74 %, pulse rate 58.2 bpm in both runs). Light pressure was noisier and less pure (48 to 56 %). Firm pressure removed the pulse (AC/DC about 0.17 %, no valid rate).
- Repeat placements at the same pressure differ in AC/DC by about 1.1 to 1.8 percentage points, so AC/DC is not a stable absolute measure.
- Movement: noise (8 to 40 Hz) rose to 352 counts (about 3 to 5 times the stationary value), spectral purity fell to 34 %, and IR and red pulse rates disagreed (54.4 vs 52.5 bpm). The AC/DC value includes motion artifact and must not be read as pulse amplitude. The firmware's quality gating should reject these segments; this was not checked on the full Phase 4 pipeline.
- Limits: one subject, two runs per condition, ECG not connected, pressure levels judged by feel (not measured).

### On-board test suites

`pio test -e esp32_test` on the real board with sensors connected and a jumper GPIO25 to GPIO33. Outputs: `recordings/esp32_test.txt` (first run) and `recordings/esp32_test_loopback.txt` (loopback rerun).

| Suite | Cases | Result | What it covers |
| --- | --- | --- | --- |
| `test_hw_sensors` | 4 | pass | MAX30102 part ID, MAX30003 info, both sensors configure, interrupt acquisition rates |
| `test_hw_timebase` | 3 | pass | timestamp equals `esp_timer`, monotonic, 1 MHz against CPU cycle counter |
| `test_hw_irq_loopback` | 5 | pass (after reseating the jumper) | edge ISR timestamps over 1000 driven edges: none missed, average latency under 20 us, maximum under 50 us, no timestamp earlier than the edge; repeated while BLE advertises |
| `test_hw_ble` | 6 | pass | advertising, standard (HRS, PLX) and custom services, finger sensor location, publish with no central, BLE on core 0 |
| `test_hw_ring_buffer_cross_core` | 1 | pass | lossless, ordered transfer between cores |

Note: the first run of the loopback suite failed 3 cases because the jumper was not making contact ("jumper GPIO25-GPIO33 missing", 1000 edges missed); the test itself detects this. The suite prints pass/fail only, so the exact latency values are not recorded; the thresholds above are what it enforces (latency includes the `digitalWrite`).

### Perfusion index (firmware feature)

The firmware reports a perfusion index (median of the last 8 IR beats of 100 x AC/DC, trough-to-peak of the 0.5 to 5 Hz bandpassed pulse over the beat baseline) in the status packet and on the web page. Host tests on synthetic PPG with 1, 2 and 3 % perfusion give 0.88, 1.74 and 2.64 %, so it scales linearly but reads about 12 % lower than the absorption amplitude (the bandpass and the dicrotic wave). It uses a different band and detrending than the 1.2 s peak-to-peak AC/DC above, so do not mix the two in one table. Hardware values from the live firmware have not been recorded yet.

### Observed effects worth reporting

- A shorted/stuck MAX30102 INT line (first set of breakouts) made the PPG run on timed reads: 85 samples/s and about 70 FIFO overflows per 5 s (`phase3_ppgonly`). With INT working: 100 samples/s and no overflows.
- 60 Hz pickup: 62 % of ECG power while the laptop was on its charger, 0.3 to 0.5 % on battery with firm contact.
- Removing the stuck-line retry bug (edges consumed as polled reads) dropped ECG polled reads from about 3 % of batches to 1 in total (`phase3_fix` log).

## Not yet done: what is needed

| Test | Procedure | Output |
| --- | --- | --- |
| BPM vs independent reference | Preferred: function generator with an ECG-like waveform, attenuated to about 1 mV (resistor divider) at 60, 90, 120 bpm, 60 s each, Phase 3 recording. Alternative: fingertip pulse oximeter or smartwatch on the other hand, reference value written down every 10 s. | BPM error per rate |
| ECG contact stability | After electrical-safety review: 5 recordings of 60 s (Phase 4), re-placing electrodes each time, plus mild arm movement. | time to valid HR, contact flag drops |
| BLE packet loss | Count gaps in raw record timestamps in the web page (to be added), 5 min run. | missing records per 1000 |
| Displayed vs transmitted values | Compare web page tiles to the serial `V,...` lines recorded at the same time. | agreement |
| Algorithm vs manual check | Replay a recording through the DSP on the host and compare beats with manually marked R-peaks. | sensitivity, PPV, timing error |

## Known limits

- The MAX30102 INT wire is a reliability risk on the bench: it dropped out during three recordings (a loose wire; `place_move` first take, early lighting runs). When INT is lost, PPG falls back to timed reads, whose interval (about 340 ms) is longer than the FIFO fill time (320 ms), so samples are lost (about 85 to 89 samples/s, hundreds of FIFO overflows). Shortening the fallback interval below about 150 ms is a proposed firmware fix, not yet implemented.
- All five MAX30102 breakouts tested show continuity between INT and GND when unpowered and unconnected; the cause is unknown. With the board powered and INT wired to GPIO27 the line works.
- SpO2 uses the generic Maxim curve and is uncalibrated; do not report accuracy for it.
- ECG delay constant (113.610 ms) is from the Analog Devices application note measured with DHPF bypassed; this firmware runs DHPF on.
- PAT to foot may be detected late on the upstroke (foot-to-peak only about 57 ms in Phase 4).
- One subject; PPG pulse amplitude varies by 10x with contact.
